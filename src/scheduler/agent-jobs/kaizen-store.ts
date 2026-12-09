import { queryOne } from "../../db/port/db-port.js";
import type { DbQueryable } from "../../db/port/types.js";

export interface KaizenResult {
  id: string;
  started_at: number | null;
  report: string | null;
}

export interface KaizenAttempt {
  id: string;
  repository_key: string;
  project: string;
  title: string;
  task_reference: string;
  expires_at: number;
}

/** Tracks trusted cron registrations, result application and Git return work. */
export function createKaizenStore(db: DbQueryable) {
  return {
    /**
     * 登録した指令を結果の引き取りの対象にする。 指令の登録と同じトランザクション (tx) の中で呼ぶ
     * (InstructionService.registerOnce の onRegistered)。
     */
    async track(tx: DbQueryable, instructionId: string): Promise<void> {
      await tx.exec("INSERT INTO kaizen_cloud_results (instruction_id) VALUES (?)", [instructionId]);
    },
    async tracked(id: string): Promise<boolean> {
      return !!(await queryOne(db, "SELECT 1 FROM kaizen_cloud_results WHERE instruction_id = ?", [id]));
    },
    async ready(): Promise<KaizenResult[]> {
      return db.query<KaizenResult>(`SELECT i.id, k.started_at, k.report FROM kaizen_cloud_results k
        JOIN agent_instructions i ON i.id = k.instruction_id
        WHERE i.status = 'done' AND k.posted_at IS NULL ORDER BY i.finished_at LIMIT 20`);
    },
    async claim(id: string, now: number): Promise<boolean> {
      const result = await db.exec(
        "UPDATE kaizen_cloud_results SET started_at = ? WHERE instruction_id = ? AND started_at IS NULL",
        [now, id],
      );
      return result.changes === 1;
    },
    async recordReport(id: string, report: string): Promise<void> {
      await db.exec("UPDATE kaizen_cloud_results SET report = ? WHERE instruction_id = ? AND report IS NULL", [report, id]);
    },
    async markPosted(id: string, now: number): Promise<void> {
      await db.exec("UPDATE kaizen_cloud_results SET posted_at = ? WHERE instruction_id = ?", [now, id]);
    },
    async reserveAttempt(attempt: KaizenAttempt): Promise<void> {
      await db.exec(`INSERT INTO kaizen_cloud_attempts (id, repository_key, project, title, task_reference, expires_at)
        VALUES (?, ?, ?, ?, ?, ?)`, [
        attempt.id, attempt.repository_key, attempt.project, attempt.title, attempt.task_reference, attempt.expires_at,
      ]);
    },
    async pendingAttempts(): Promise<KaizenAttempt[]> {
      return db.query<KaizenAttempt>(`SELECT id, repository_key, project, title, task_reference, expires_at
        FROM kaizen_cloud_attempts WHERE finished_at IS NULL ORDER BY expires_at`);
    },
    async finishAttempt(id: string, now: number): Promise<void> {
      await db.exec("UPDATE kaizen_cloud_attempts SET finished_at = ? WHERE id = ?", [now, id]);
    },
    async prune(before: number): Promise<void> {
      await db.exec(`DELETE FROM kaizen_cloud_results WHERE NOT EXISTS
        (SELECT 1 FROM agent_instructions WHERE id = kaizen_cloud_results.instruction_id)`);
      await db.exec("DELETE FROM kaizen_cloud_attempts WHERE finished_at < ?", [before]);
    },
  };
}

export type KaizenStore = ReturnType<typeof createKaizenStore>;
