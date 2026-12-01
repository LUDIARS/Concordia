import type { Database } from "better-sqlite3";
import { autoLoopBusinessDate, canReserve, type Candidate } from "./policy.js";

export type TaskPhase = "unclear" | "approval" | "approved" | "answered" | "declined" |
  "implemented" | "reserved" | "delegated" | "pr_submitted" | "completed" | "failed";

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
      CREATE TABLE IF NOT EXISTS auto_loop_days (date TEXT PRIMARY KEY);
      CREATE TABLE IF NOT EXISTS auto_loop_tasks (
        reference TEXT PRIMARY KEY, project TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, runId TEXT UNIQUE, questionId INTEGER, attempt INTEGER NOT NULL,
        clarification TEXT
      );
      CREATE TABLE IF NOT EXISTS auto_loop_activity (
        date TEXT NOT NULL, project TEXT NOT NULL, reference TEXT NOT NULL, title TEXT NOT NULL,
        phase TEXT NOT NULL, detail TEXT NOT NULL, PRIMARY KEY (date, reference, phase)
      );
      CREATE TABLE IF NOT EXISTS auto_loop_delivery (
        key TEXT PRIMARY KEY, channelId TEXT NOT NULL, startedAt INTEGER NOT NULL, messageId TEXT
      );
    `);
  }

  enabled(): Set<string> {
    const rows = this.db.prepare("SELECT code FROM auto_loop_projects").all() as Array<{ code: string }>;
    return new Set(rows.map((row) => row.code));
  }

  isEnabled(code: string): boolean {
    return !!this.db.prepare("SELECT 1 FROM auto_loop_projects WHERE code=?").get(code);
  }

  setEnabled(code: string, enabled: boolean): void {
    if (enabled) this.db.prepare("INSERT OR IGNORE INTO auto_loop_projects (code) VALUES (?)").run(code);
    else this.db.prepare("DELETE FROM auto_loop_projects WHERE code=?").run(code);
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
      this.db.prepare(`INSERT INTO auto_loop_tasks (reference, project, title, version, phase, detail, questionId, attempt, clarification)
        VALUES (@reference,@project,@title,@version,@phase,@detail,@questionId,1,@clarification)
        ON CONFLICT(reference) DO UPDATE SET project=excluded.project, title=excluded.title, version=excluded.version,
          phase=excluded.phase, detail=excluded.detail, questionId=excluded.questionId, attempt=attempt+1, clarification=excluded.clarification
        WHERE runId IS NULL`).run({ ...task, version, phase, detail, questionId, clarification });
      this.activity({ ...task, phase, detail }, now);
    })();
  }

  answer(row: LoopTask, phase: "approved" | "answered" | "declined", detail: string): void {
    const clarification = phase === "answered" ? [row.clarification, detail].filter(Boolean).join("\n") : row.clarification;
    this.db.prepare("UPDATE auto_loop_tasks SET phase=?, detail=?, clarification=? WHERE reference=? AND phase=? AND questionId=?")
      .run(phase, detail, clarification, row.reference, row.phase, row.questionId);
  }

  reserve(task: Candidate, version: string, runId: string, limit: number, globalLimit: number, globalUsed: number): boolean {
    return this.db.transaction(() => {
      const { count } = this.db.prepare("SELECT count(*) AS count FROM auto_loop_tasks WHERE phase IN ('reserved','delegated','pr_submitted')")
        .get() as { count: number };
      if (!this.isEnabled(task.project) || !canReserve(limit, count, globalLimit, globalUsed)) return false;
      return this.db.prepare(`INSERT INTO auto_loop_tasks (reference,project,title,version,phase,detail,runId,attempt)
        VALUES (@reference,@project,@title,@version,'reserved','',@runId,1)
        ON CONFLICT(reference) DO UPDATE SET phase='reserved', version=excluded.version, runId=excluded.runId, detail=''
        WHERE auto_loop_tasks.runId IS NULL AND auto_loop_tasks.phase NOT IN ('unclear','approval')
          AND (auto_loop_tasks.phase NOT IN ('implemented','declined') OR auto_loop_tasks.version<>excluded.version)`)
        .run({ ...task, version, runId }).changes === 1;
    }).immediate();
  }

  advance(row: LoopTask, phase: "delegated" | "pr_submitted" | "completed" | "failed", detail: string, now: number): void {
    this.db.transaction(() => {
      const result = this.db.prepare("UPDATE auto_loop_tasks SET phase=?, detail=? WHERE runId=? AND phase=?")
        .run(phase, detail, row.runId, row.phase);
      if (result.changes) this.activity({ ...row, phase, detail }, now);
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
    return !!this.db.prepare("SELECT 1 FROM auto_loop_tasks WHERE questionId=? AND phase IN ('unclear','approval')").get(id);
  }
}
