import type { Database } from "better-sqlite3";
import { autoLoopBusinessDate, canReserve, type Candidate } from "./policy.js";
import { isAutoLoopTarget } from "./scope-policy.js";
import { resumeAfterAnswer } from "./human-gate.js";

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
  phase: TaskPhase;
  detail: string;
}

export class AutoLoopRepository {
  constructor(private readonly db: Database) {
    db.exec(`
      CREATE TABLE IF NOT EXISTS auto_loop_projects (code TEXT PRIMARY KEY);
      CREATE TABLE IF NOT EXISTS auto_loop_categories (label TEXT PRIMARY KEY);
      CREATE TABLE IF NOT EXISTS auto_loop_modes (mode TEXT PRIMARY KEY);
      CREATE TABLE IF NOT EXISTS auto_loop_days (date TEXT PRIMARY KEY);
      CREATE TABLE IF NOT EXISTS auto_loop_tasks (
        reference TEXT PRIMARY KEY, project TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, runId TEXT UNIQUE, questionId INTEGER, attempt INTEGER NOT NULL,
        clarification TEXT, category TEXT
      );
      CREATE TABLE IF NOT EXISTS auto_loop_activity (
        date TEXT NOT NULL, project TEXT NOT NULL, reference TEXT NOT NULL, title TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, PRIMARY KEY (date, reference, phase)
      );
      CREATE TABLE IF NOT EXISTS auto_loop_delivery (
        key TEXT PRIMARY KEY, channelId TEXT NOT NULL, startedAt INTEGER NOT NULL, messageId TEXT
      );
      CREATE TABLE IF NOT EXISTS auto_loop_stall_observations (
        runId TEXT PRIMARY KEY, fingerprint TEXT NOT NULL, changedAt INTEGER NOT NULL
      );
    `);
    db.transaction(() => {
      const columns = db.pragma("table_info(auto_loop_tasks)") as Array<{ name: string }>;
      if (!columns.some(column => column.name === "category")) db.exec("ALTER TABLE auto_loop_tasks ADD COLUMN category TEXT");
      if (!columns.some(column => column.name === "stopSessionId")) db.exec("ALTER TABLE auto_loop_tasks ADD COLUMN stopSessionId TEXT");
    }).immediate();
  }

  enabled(): Set<string> {
    const rows = this.db.prepare("SELECT code FROM auto_loop_projects").all() as Array<{ code: string }>;
    return new Set(rows.map((row) => row.code));
  }

  setEnabled(code: string, enabled: boolean): void {
    if (enabled) this.db.prepare("INSERT OR IGNORE INTO auto_loop_projects (code) VALUES (?)").run(code);
    else this.db.prepare("DELETE FROM auto_loop_projects WHERE code=?").run(code);
  }

  enabledCategories(): Set<string> {
    const rows = this.db.prepare("SELECT label FROM auto_loop_categories").all() as Array<{ label: string }>;
    return new Set(rows.map(row => row.label));
  }

  setCategoryEnabled(label: string, enabled: boolean): void {
    if (enabled) this.db.prepare("INSERT OR IGNORE INTO auto_loop_categories (label) VALUES (?)").run(label);
    else this.db.prepare("DELETE FROM auto_loop_categories WHERE label=?").run(label);
  }

  /** CC-AL-INV-11: stampede mode is one persisted switch shared by API, Web and Discord. */
  stampede(): boolean {
    return !!this.db.prepare("SELECT 1 FROM auto_loop_modes WHERE mode='stampede'").get();
  }

  setStampede(enabled: boolean): void {
    if (enabled) this.db.prepare("INSERT OR IGNORE INTO auto_loop_modes (mode) VALUES ('stampede')").run();
    else this.db.prepare("DELETE FROM auto_loop_modes WHERE mode='stampede'").run();
  }

  /** Candidates come only from Actio-linked projects, so stampede makes each of them a target. */
  isTarget(task: Candidate): boolean {
    return this.stampede() || isAutoLoopTarget(task, this.enabled(), this.enabledCategories());
  }

  task(reference: string): LoopTask | undefined {
    return this.db.prepare("SELECT * FROM auto_loop_tasks WHERE reference=?").get(reference) as LoopTask | undefined;
  }

  tasks(...phases: TaskPhase[]): LoopTask[] {
    return this.db.prepare(`SELECT * FROM auto_loop_tasks WHERE phase IN (${phases.map(() => "?").join(",")})`)
      .all(...phases) as LoopTask[];
  }

  record(task: Candidate, version: string, phase: TaskPhase, detail: string, now: number,
    questionId: number | null = null, clarification: string | null = null): void {
    this.db.transaction(() => {
      this.db.prepare(`INSERT INTO auto_loop_tasks (reference, project, title, version, phase, detail, questionId, attempt, clarification, category)
        VALUES (@reference,@project,@title,@version,@phase,@detail,@questionId,1,@clarification,@category)
        ON CONFLICT(reference) DO UPDATE SET project=excluded.project, title=excluded.title, version=excluded.version,
          phase=excluded.phase, detail=excluded.detail, questionId=excluded.questionId, attempt=attempt+1,
          clarification=excluded.clarification, category=excluded.category
        WHERE runId IS NULL`).run({ ...task, version, phase, detail, questionId, clarification, category: task.category ?? null });
      if (phase !== "preflight_ready") this.activity({ ...task, phase, detail }, now);
    })();
  }

  answer(row: LoopTask, detail: string): void {
    const clarification = resumeAfterAnswer(row.clarification, detail);
    this.db.prepare("UPDATE auto_loop_tasks SET phase='answered', detail=?, clarification=? WHERE reference=? AND phase='unclear' AND questionId=?")
      .run(detail, clarification, row.reference, row.questionId);
  }

  resolvePreconfirmation(row: LoopTask, version: string | null, answer: string, decline: boolean, now: number): void {
    this.db.transaction(() => {
      const phase = version === null ? "preflight_ready" : decline ? "declined" : "preflight_confirmed";
      const result = this.db.prepare(`UPDATE auto_loop_tasks SET phase=?, version=?, detail='', clarification=?, questionId=NULL
        WHERE reference=? AND phase='preconfirm' AND questionId=?`)
        .run(phase, version ?? "", version === null ? null : answer, row.reference, row.questionId);
      if (result.changes && version !== null) this.activity({ ...row, phase, detail: "Actio に人間の判断を記録しました。" }, now);
    })();
  }

  invalidatePreflight(row: LoopTask): void {
    this.db.prepare(`UPDATE auto_loop_tasks SET phase='preflight_ready', version='', detail='', clarification=NULL
      WHERE reference=? AND phase=? AND version=? AND runId IS NULL`).run(row.reference, row.phase, row.version);
  }

  observeStall(runId: string, fingerprint: string | null, now: number): number {
    if (fingerprint === null) {
      this.db.prepare("DELETE FROM auto_loop_stall_observations WHERE runId=?").run(runId);
      return now;
    }
    const observation = this.db.prepare(`INSERT INTO auto_loop_stall_observations (runId,fingerprint,changedAt)
      VALUES (?,?,?) ON CONFLICT(runId) DO UPDATE SET
      changedAt=CASE WHEN fingerprint=excluded.fingerprint THEN changedAt ELSE excluded.changedAt END,
      fingerprint=excluded.fingerprint RETURNING changedAt`).get(runId, fingerprint, now) as { changedAt: number };
    return observation.changedAt;
  }

  reserve(task: Candidate, version: string, runId: string, limit: number, globalLimit: number, globalUsed: number): boolean {
    return this.db.transaction(() => {
      const { count } = this.db.prepare("SELECT count(*) AS count FROM auto_loop_tasks WHERE phase IN ('reserved','delegated','pr_submitted','stopping')")
        .get() as { count: number };
      if (!this.isTarget(task) || !canReserve(limit, count, globalLimit, globalUsed)) return false;
      return this.db.prepare(`INSERT INTO auto_loop_tasks (reference,project,title,version,phase,detail,runId,attempt,category)
        VALUES (@reference,@project,@title,@version,'reserved','',@runId,1,@category)
        ON CONFLICT(reference) DO UPDATE SET phase='reserved', version=excluded.version, runId=excluded.runId, detail='',
          project=excluded.project, title=excluded.title, category=excluded.category
        WHERE auto_loop_tasks.runId IS NULL AND auto_loop_tasks.phase NOT IN ('unclear','preconfirm','preflight_needed')
          AND (auto_loop_tasks.phase NOT IN ('implemented','declined') OR auto_loop_tasks.version<>excluded.version)`)
        .run({ ...task, version, runId, category: task.category ?? null }).changes === 1;
    }).immediate();
  }

  advance(row: LoopTask, phase: "delegated" | "pr_submitted" | "completed" | "failed" | "stopping" | "timed_out",
    detail: string, now: number, stopSessionId: string | null = null): boolean {
    return this.db.transaction(() => {
      const result = this.db.prepare("UPDATE auto_loop_tasks SET phase=?, detail=?, stopSessionId=? WHERE runId=? AND phase=?")
        .run(phase, detail, stopSessionId, row.runId, row.phase);
      if (result.changes) this.activity({ ...row, phase, detail }, now);
      if (result.changes && (phase === "completed" || phase === "failed" || phase === "timed_out")) {
        this.db.prepare("DELETE FROM auto_loop_stall_observations WHERE runId=?").run(row.runId);
      }
      return result.changes === 1;
    })();
  }

  private activity(line: ReportLine, now: number): void {
    this.db.prepare(`INSERT OR REPLACE INTO auto_loop_activity (date,project,reference,title,phase,detail)
      VALUES (@date,@project,@reference,@title,@phase,@detail)`).run({ ...line, date: autoLoopBusinessDate(now) });
  }

  reportDates(before: string): string[] {
    const rows = this.db.prepare(`SELECT date FROM (SELECT date FROM auto_loop_activity UNION SELECT date FROM auto_loop_days)
      LEFT JOIN auto_loop_delivery ON key='day:' || date
      WHERE date < ? AND messageId IS NULL ORDER BY date`).all(before) as Array<{ date: string }>;
    return rows.map((row) => row.date);
  }

  registerDay(now: number): void {
    this.db.prepare("INSERT OR IGNORE INTO auto_loop_days (date) VALUES (?)").run(autoLoopBusinessDate(now));
  }

  report(date: string): ReportLine[] {
    return this.db.prepare("SELECT project,reference,title,phase,detail FROM auto_loop_activity WHERE date=? ORDER BY project,reference,rowid")
      .all(date) as ReportLine[];
  }

  delivery(key: string): { channelId: string; startedAt: number; messageId: string | null } | undefined {
    return this.db.prepare("SELECT channelId,startedAt,messageId FROM auto_loop_delivery WHERE key=?").get(key) as
      { channelId: string; startedAt: number; messageId: string | null } | undefined;
  }

  reserveDelivery(key: string, channelId: string, now: number): boolean {
    return this.db.prepare("INSERT OR IGNORE INTO auto_loop_delivery (key,channelId,startedAt) VALUES (?,?,?)")
      .run(key, channelId, now).changes === 1;
  }

  retryDelivery(key: string, previousStart: number, now: number): boolean {
    return this.db.prepare("UPDATE auto_loop_delivery SET startedAt=? WHERE key=? AND startedAt=? AND messageId IS NULL")
      .run(now, key, previousStart).changes === 1;
  }

  delivered(key: string, messageId: string): void {
    this.db.prepare("UPDATE auto_loop_delivery SET messageId=? WHERE key=? AND messageId IS NULL").run(messageId, key);
  }

  ownsQuestion(id: number): boolean {
    return !!this.db.prepare("SELECT 1 FROM auto_loop_tasks WHERE questionId=? AND phase IN ('unclear','preconfirm')").get(id);
  }
}
