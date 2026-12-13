/**
 * 送り手の永続ジョブの表 gen5_jobs (migration 185、 spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-03)。
 * 状態の遷移は条件付き UPDATE (pending → running の取り出しは 1 か所だけが取れる)。
 */
import { queryOne } from "../../db/port/db-port.js";
import type { DbQueryable } from "../../db/port/types.js";
import type { Gen5JobKind } from "../domain/driver-keys.js";
import type { Gen5Job, Gen5JobStore } from "../application/driver-ports.js";

type Row = Omit<Gen5Job, "attempts" | "next_attempt_at"> & { attempts: number | string; next_attempt_at: number | string };

/** Postgres の bigint は文字列で返ることがあるので数に揃える。 */
function toJob(row: Row): Gen5Job {
  return { ...row, attempts: Number(row.attempts), next_attempt_at: Number(row.next_attempt_at) };
}

const placeholders = (n: number): string => Array.from({ length: n }, () => "?").join(",");

export class SqlGen5JobStore implements Gen5JobStore {
  constructor(private readonly db: DbQueryable) {}

  async enqueue(job: { key: string; kind: Gen5JobKind; project_code: string; origin_key: string; payload?: string | null }, now: number): Promise<boolean> {
    const result = await this.db.exec(`INSERT INTO gen5_jobs
      (key, kind, project_code, origin_key, state, attempts, next_attempt_at, payload, last_error, created_at, updated_at)
      VALUES (?, ?, ?, ?, 'pending', 0, ?, ?, NULL, ?, ?) ON CONFLICT(key) DO NOTHING`,
    [job.key, job.kind, job.project_code, job.origin_key, now, job.payload ?? null, now, now]);
    return result.changes === 1;
  }

  async due(kinds: readonly Gen5JobKind[], now: number, limit: number): Promise<Gen5Job[]> {
    if (kinds.length === 0) return [];
    const rows = await this.db.query<Row>(`SELECT key, kind, project_code, origin_key, state, attempts, next_attempt_at, payload, last_error
      FROM gen5_jobs WHERE state = 'pending' AND kind IN (${placeholders(kinds.length)}) AND next_attempt_at <= ?
      ORDER BY next_attempt_at, created_at LIMIT ?`, [...kinds, now, limit]);
    return rows.map(toJob);
  }

  async claim(key: string, now: number): Promise<boolean> {
    const result = await this.db.exec("UPDATE gen5_jobs SET state = 'running', updated_at = ? WHERE key = ? AND state = 'pending'", [now, key]);
    return result.changes === 1;
  }

  async finish(key: string, state: "done" | "failed", now: number, patch: { payload?: string | null; last_error?: string | null } = {}): Promise<void> {
    const current = await this.find(key);
    await this.db.exec("UPDATE gen5_jobs SET state = ?, payload = ?, last_error = ?, updated_at = ? WHERE key = ?", [
      state, patch.payload !== undefined ? patch.payload : current?.payload ?? null, patch.last_error ?? null, now, key,
    ]);
  }

  async retry(key: string, nextAttemptAt: number, now: number, patch: { attempts: number; payload?: string | null; last_error: string | null }): Promise<void> {
    const current = await this.find(key);
    await this.db.exec(`UPDATE gen5_jobs SET state = 'pending', attempts = ?, next_attempt_at = ?, payload = ?, last_error = ?, updated_at = ?
      WHERE key = ?`, [
      patch.attempts, nextAttemptAt, patch.payload !== undefined ? patch.payload : current?.payload ?? null, patch.last_error, now, key,
    ]);
  }

  async recoverRunning(now: number): Promise<number> {
    const result = await this.db.exec(`UPDATE gen5_jobs SET state = 'pending', attempts = attempts + 1, next_attempt_at = ?,
      last_error = 'Cc stopped while the job was running', updated_at = ? WHERE state = 'running'`, [now, now]);
    return result.changes;
  }

  async find(key: string): Promise<Gen5Job | null> {
    const row = await queryOne<Row>(this.db, `SELECT key, kind, project_code, origin_key, state, attempts, next_attempt_at, payload, last_error
      FROM gen5_jobs WHERE key = ?`, [key]);
    return row ? toJob(row) : null;
  }
}
