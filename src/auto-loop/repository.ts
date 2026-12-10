import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import { argsOf } from "../db/port/named-args.js";
import { execStatements, lazySchema } from "../db/port/lazy-schema.js";
import { columnNames } from "../db/port/schema-introspection.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import { autoLoopBusinessDate, canReserve, type Candidate } from "./policy.js";
import { isAutoLoopTarget } from "./scope-policy.js";
import { resumeAfterAnswer } from "./human-gate.js";
import { REGRESSION_SCHEMA, RegressionRepository } from "./regression-repository.js";

export type TaskPhase = "unclear" | "approval" | "approved" | "answered" | "declined" |
  "implemented" | "reserved" | "delegated" | "pr_submitted" | "completed" | "failed" |
  "preflight_ready" | "preflight_needed" | "preflight_confirmed" | "preconfirm" | "stopping" | "timed_out";

export interface LoopTask {
  project: string;
  reference: string;
  title: string;
  version: string;
  phase: TaskPhase;
  detail: string;
  runId: string | null;
  questionId: number | null;
  attempt: number;
  clarification: string | null;
  category: string | null;
  stopSessionId?: string | null;
}

export interface ReportLine {
  project: string;
  reference: string;
  title: string;
  phase: TaskPhase | "regression";
  detail: string;
}

export class AutoLoopRepository {
  /** 表は初回の利用で作る (constructor では DDL を待てない。 spec/design/db-port.md §9)。 */
  private readonly schema: () => Promise<void>;
  readonly regressions: RegressionRepository;

  /** `schema` はトランザクションの中で作る repo に渡す (表は外側の repo が用意済み)。 */
  constructor(private readonly db: DbQueryable, schema?: () => Promise<void>) {
    this.schema = schema ?? lazySchema(db, async (d) => {
      await execStatements(d, [
      `CREATE TABLE IF NOT EXISTS auto_loop_projects (code TEXT PRIMARY KEY)`,
      `CREATE TABLE IF NOT EXISTS auto_loop_categories (label TEXT PRIMARY KEY)`,
      `CREATE TABLE IF NOT EXISTS auto_loop_modes (mode TEXT PRIMARY KEY)`,
      `CREATE TABLE IF NOT EXISTS auto_loop_days (date TEXT PRIMARY KEY)`,
      `CREATE TABLE IF NOT EXISTS auto_loop_tasks (
        reference TEXT PRIMARY KEY, project TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, runId TEXT UNIQUE, questionId INTEGER, attempt INTEGER NOT NULL,
        clarification TEXT, category TEXT
      )`,
      `CREATE TABLE IF NOT EXISTS auto_loop_activity (
        date TEXT NOT NULL, project TEXT NOT NULL, reference TEXT NOT NULL, title TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, PRIMARY KEY (date, reference, phase)
      )`,
      `CREATE TABLE IF NOT EXISTS auto_loop_delivery (
        key TEXT PRIMARY KEY, channelId TEXT NOT NULL, startedAt INTEGER NOT NULL, messageId TEXT
      )`,
      `CREATE TABLE IF NOT EXISTS auto_loop_stall_observations (
        runId TEXT PRIMARY KEY, fingerprint TEXT NOT NULL, changedAt INTEGER NOT NULL
      )`,
      ]);
      const columns = await columnNames(d, "auto_loop_tasks");
      if (!columns.has("category")) await d.exec("ALTER TABLE auto_loop_tasks ADD COLUMN category TEXT");
      if (!columns.has("stopSessionId")) await d.exec("ALTER TABLE auto_loop_tasks ADD COLUMN stopSessionId TEXT");
      await execStatements(d, REGRESSION_SCHEMA);
    });
    // 回帰の台帳も同じ schema で用意する (auto_loop_tasks と枠を共有するため)。
    this.regressions = new RegressionRepository(db, this.schema);
  }

  async enabled(): Promise<Set<string>> {
    await this.schema();
    const rows = await this.db.query<{ code: string }>("SELECT code FROM auto_loop_projects");
    return new Set(rows.map((row) => row.code));
  }

  async setEnabled(code: string, enabled: boolean): Promise<void> {
    await this.schema();
    if (enabled) (await this.db.exec("INSERT INTO auto_loop_projects (code) VALUES (?) ON CONFLICT DO NOTHING", [code]));
    else (await this.db.exec("DELETE FROM auto_loop_projects WHERE code=?", [code]));
  }

  async enabledCategories(): Promise<Set<string>> {
    await this.schema();
    const rows = await this.db.query<{ label: string }>("SELECT label FROM auto_loop_categories");
    return new Set(rows.map(row => row.label));
  }

  async setCategoryEnabled(label: string, enabled: boolean): Promise<void> {
    await this.schema();
    if (enabled) (await this.db.exec("INSERT INTO auto_loop_categories (label) VALUES (?) ON CONFLICT DO NOTHING", [label]));
    else (await this.db.exec("DELETE FROM auto_loop_categories WHERE label=?", [label]));
  }

  /** CC-AL-INV-11: stampede mode is one persisted switch shared by API, Web and Discord. */
  async stampede(): Promise<boolean> {
    await this.schema();
    return !!(await queryOne(this.db, "SELECT 1 FROM auto_loop_modes WHERE mode='stampede'"));
  }

  async setStampede(enabled: boolean): Promise<void> {
    await this.schema();
    if (enabled) (await this.db.exec("INSERT INTO auto_loop_modes (mode) VALUES ('stampede') ON CONFLICT DO NOTHING"));
    else (await this.db.exec("DELETE FROM auto_loop_modes WHERE mode='stampede'"));
  }

  /** Candidates come only from Actio-linked projects, so stampede makes each of them a target. */
  async isTarget(task: Pick<Candidate, "project" | "category">): Promise<boolean> {
    await this.schema();
    return await this.stampede() || isAutoLoopTarget(task, await this.enabled(), await this.enabledCategories());
  }

  async task(reference: string): Promise<LoopTask | null> {
    await this.schema();
    return await queryOne<LoopTask>(this.db, "SELECT * FROM auto_loop_tasks WHERE reference=?", [reference]);
  }

  async tasks(...phases: TaskPhase[]): Promise<LoopTask[]> {
    await this.schema();
    return await this.db.query<LoopTask>(`SELECT * FROM auto_loop_tasks WHERE phase IN (${phases.map(() => "?").join(",")})`, [...phases]);
  }

  async record(task: Candidate, version: string, phase: TaskPhase, detail: string, now: number,
    questionId: number | null = null, clarification: string | null = null): Promise<void> {
    await this.schema();
    await inWriteTransaction(this.db, async (tx) => {
      const repo = new AutoLoopRepository(tx, async () => undefined);
      await tx.exec(`INSERT INTO auto_loop_tasks (reference, project, title, version, phase, detail, "questionId", attempt, clarification, category)
        VALUES (?,?,?,?,?,?,?,1,?,?)
        ON CONFLICT(reference) DO UPDATE SET project=excluded.project, title=excluded.title, version=excluded.version,
          phase=excluded.phase, detail=excluded.detail, "questionId"=excluded."questionId", attempt=auto_loop_tasks.attempt+1,
          clarification=excluded.clarification, category=excluded.category
        WHERE auto_loop_tasks."runId" IS NULL`, argsOf({ ...task, version, phase, detail, questionId, clarification, category: task.category ?? null }, "reference", "project", "title", "version", "phase", "detail", "questionId", "clarification", "category"));
      if (phase !== "preflight_ready") await repo.activity({ ...task, phase, detail }, now);
    });
  }

  async answer(row: LoopTask, detail: string): Promise<void> {
    await this.schema();
    const clarification = resumeAfterAnswer(row.clarification, detail);
    await this.db.exec(`UPDATE auto_loop_tasks SET phase='answered', detail=?, clarification=? WHERE reference=? AND phase='unclear' AND "questionId"=?`, [detail, clarification, row.reference, row.questionId]);
  }

  async resolvePreconfirmation(row: LoopTask, version: string | null, answer: string, decline: boolean, now: number): Promise<void> {
    await this.schema();
    await inWriteTransaction(this.db, async (tx) => {
      const repo = new AutoLoopRepository(tx, async () => undefined);
      const phase = version === null ? "preflight_ready" : decline ? "declined" : "preflight_confirmed";
      const result = await tx.exec(`UPDATE auto_loop_tasks SET phase=?, version=?, detail='', clarification=?, "questionId"=NULL
        WHERE reference=? AND phase='preconfirm' AND "questionId"=?`, [phase, version ?? "", version === null ? null : answer, row.reference, row.questionId]);
      if (result.changes && version !== null) await repo.activity({ ...row, phase, detail: "Actio に人間の判断を記録しました。" }, now);
    });
  }

  async invalidatePreflight(row: LoopTask): Promise<void> {
    await this.schema();
    await this.db.exec(`UPDATE auto_loop_tasks SET phase='preflight_ready', version='', detail='', clarification=NULL
      WHERE reference=? AND phase=? AND version=? AND "runId" IS NULL`, [row.reference, row.phase, row.version]);
  }

  async observeStall(runId: string, fingerprint: string | null, now: number): Promise<number> {
    await this.schema();
    if (fingerprint === null) {
      await this.db.exec('DELETE FROM auto_loop_stall_observations WHERE "runId"=?', [runId]);
      return now;
    }
    const observation = await queryOne<{ changedAt: number }>(this.db, `INSERT INTO auto_loop_stall_observations ("runId",fingerprint,"changedAt")
      VALUES (?,?,?) ON CONFLICT("runId") DO UPDATE SET
      "changedAt"=CASE WHEN auto_loop_stall_observations.fingerprint=excluded.fingerprint
        THEN auto_loop_stall_observations."changedAt" ELSE excluded."changedAt" END,
      fingerprint=excluded.fingerprint RETURNING "changedAt"`, [runId, fingerprint, now]);
    return observation!.changedAt;
  }

  async reserve(task: Candidate, version: string, runId: string, limit: number, globalLimit: number, globalUsed: number): Promise<boolean> {
    await this.schema();
    return await inWriteTransaction(this.db, async (tx) => {
      const repo = new AutoLoopRepository(tx, async () => undefined);
      const count = await repo.regressions.slotsUsed();
      if (!await repo.isTarget(task) || !canReserve(limit, count, globalLimit, globalUsed)) return false;
      return (await tx.exec(`INSERT INTO auto_loop_tasks (reference,project,title,version,phase,detail,"runId",attempt,category)
        VALUES (?,?,?,?,'reserved','',?,1,?)
        ON CONFLICT(reference) DO UPDATE SET phase='reserved', version=excluded.version, "runId"=excluded."runId", detail='',
          project=excluded.project, title=excluded.title, category=excluded.category
        WHERE auto_loop_tasks."runId" IS NULL AND auto_loop_tasks.phase NOT IN ('unclear','preconfirm','preflight_needed')
          AND (auto_loop_tasks.phase NOT IN ('implemented','declined') OR auto_loop_tasks.version<>excluded.version)`, argsOf({ ...task, version, runId, category: task.category ?? null }, "reference", "project", "title", "version", "runId", "category"))).changes === 1;
    });
  }

  async advance(row: LoopTask, phase: "delegated" | "pr_submitted" | "completed" | "failed" | "stopping" | "timed_out",
    detail: string, now: number, stopSessionId: string | null = null): Promise<boolean> {
    await this.schema();
    return await inWriteTransaction(this.db, async (tx) => {
      const repo = new AutoLoopRepository(tx, async () => undefined);
      const result = await tx.exec('UPDATE auto_loop_tasks SET phase=?, detail=?, "stopSessionId"=? WHERE "runId"=? AND phase=?', [phase, detail, stopSessionId, row.runId, row.phase]);
      if (result.changes) await repo.activity({ ...row, phase, detail }, now);
      if (result.changes && (phase === "completed" || phase === "failed" || phase === "timed_out")) {
        await tx.exec('DELETE FROM auto_loop_stall_observations WHERE "runId"=?', [row.runId]);
      }
      return result.changes === 1;
    });
  }

  /** 同じ日・同じ課題・同じ段の行は消して入れ直す (前の INSERT OR REPLACE と同じく並びの最後へ回す)。 呼ぶ側は書き込みのトランザクションの中。 */
  private async activity(line: ReportLine, now: number): Promise<void> {
    const date = autoLoopBusinessDate(now);
    await this.db.exec("DELETE FROM auto_loop_activity WHERE date=? AND reference=? AND phase=?", [date, line.reference, line.phase]);
    await this.db.exec(`INSERT INTO auto_loop_activity (date,project,reference,title,phase,detail)
      VALUES (?,?,?,?,?,?)`, argsOf({ ...line, date }, "date", "project", "reference", "title", "phase", "detail"));
  }

  async reportDates(before: string): Promise<string[]> {
    await this.schema();
    const rows = await this.db.query<{ date: string }>(`SELECT date FROM (
      SELECT date FROM auto_loop_activity UNION SELECT date FROM auto_loop_days UNION SELECT date FROM auto_loop_regression_reports)
      LEFT JOIN auto_loop_delivery ON key='day:' || date
      WHERE date < ? AND "messageId" IS NULL ORDER BY date`, [before]);
    return rows.map((row) => row.date);
  }

  async registerDay(now: number): Promise<void> {
    await this.schema();
    await this.db.exec("INSERT INTO auto_loop_days (date) VALUES (?) ON CONFLICT DO NOTHING", [autoLoopBusinessDate(now)]);
  }

  async report(date: string): Promise<ReportLine[]> {
    await this.schema();
    return await this.db.query<ReportLine>(`SELECT project, reference, title, phase, detail FROM (
      SELECT project,reference,title,phase,detail,rowid AS position FROM auto_loop_activity WHERE date=?
      UNION ALL
      SELECT r.project,r.reference,'期限付き回帰テスト ' || r.sourceDay,'regression',e.detail,e.rowid
      FROM auto_loop_regression_reports e JOIN auto_loop_regressions r ON r.id=e.regressionId WHERE e.date=?
    ) ORDER BY project,reference,phase='regression',position`, [date, date]);
  }

  async delivery(key: string): Promise<{ channelId: string; startedAt: number; messageId: string | null } | null> {
    await this.schema();
    return await queryOne<{ channelId: string; startedAt: number; messageId: string | null }>(this.db, 'SELECT "channelId","startedAt","messageId" FROM auto_loop_delivery WHERE key=?', [key]);
  }

  async reserveDelivery(key: string, channelId: string, now: number): Promise<boolean> {
    await this.schema();
    return (await this.db.exec('INSERT INTO auto_loop_delivery (key,"channelId","startedAt") VALUES (?,?,?) ON CONFLICT DO NOTHING', [key, channelId, now])).changes === 1;
  }

  async retryDelivery(key: string, previousStart: number, now: number): Promise<boolean> {
    await this.schema();
    return (await this.db.exec('UPDATE auto_loop_delivery SET "startedAt"=? WHERE key=? AND "startedAt"=? AND "messageId" IS NULL', [now, key, previousStart])).changes === 1;
  }

  async delivered(key: string, messageId: string): Promise<void> {
    await this.schema();
    await this.db.exec('UPDATE auto_loop_delivery SET "messageId"=? WHERE key=? AND "messageId" IS NULL', [messageId, key]);
  }

  async ownsQuestion(id: number): Promise<boolean> {
    await this.schema();
    return !!(await queryOne(this.db, `SELECT 1 FROM auto_loop_tasks WHERE "questionId"=? AND phase IN ('unclear','preconfirm')`, [id]));
  }
}
