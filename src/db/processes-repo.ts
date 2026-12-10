/**
 * processes / process_logs の DB アクセス層.
 */

import type { DbQueryable, DbValue } from "./port/types.js";
import { queryOne, inWriteTransaction } from "./port/db-port.js";
import type {
  LogLevel,
  LogStream,
  ProcessLogRow,
  ProcessRow,
  ProcessStatus,
} from "../shared/types.js";

export interface UpsertProcessInput {
  name: string;
  cwd: string;
  command: string;
  repo_path: string | null;
  repo_origin: string | null;
  log_path: string;
  metadata?: string | null;
  instance_id: string;
  generation: number;
}

export class ProcessesRepo {
  constructor(private readonly db: DbQueryable) {}

  async upsert(input: UpsertProcessInput): Promise<void> {
    await this.db.exec(`INSERT INTO processes(
           name, cwd, command, repo_path, repo_origin,
           pid, instance_id, generation, status, started_at, exited_at, exit_code, exit_signal,
           log_path, metadata
         ) VALUES (?, ?, ?, ?, ?, NULL, ?, ?, 'starting', NULL, NULL, NULL, NULL, ?, ?)
         ON CONFLICT(name) DO UPDATE SET
           cwd = excluded.cwd,
           command = excluded.command,
           repo_path = excluded.repo_path,
           repo_origin = excluded.repo_origin,
           instance_id = excluded.instance_id,
           generation = excluded.generation,
           log_path = excluded.log_path,
           metadata = excluded.metadata`, [input.name,
        input.cwd,
        input.command,
        input.repo_path,
        input.repo_origin,
        input.instance_id,
        input.generation,
        input.log_path,
        input.metadata ?? null]);
  }

  async find(name: string): Promise<ProcessRow | null> {
    return (
      (await queryOne<ProcessRow>(this.db, `SELECT * FROM processes WHERE name = ?`, [name])) ??
      null
    );
  }

  async list(filter: { status?: ProcessStatus; repo_path?: string } = {}): Promise<ProcessRow[]> {
    const where: string[] = [];
    const params: DbValue[] = [];
    if (filter.status) { where.push("status = ?"); params.push(filter.status); }
    if (filter.repo_path) { where.push("repo_path = ?"); params.push(filter.repo_path); }
    const sql =
      `SELECT * FROM processes` +
      (where.length ? ` WHERE ${where.join(" AND ")}` : ``) +
      ` ORDER BY (started_at IS NULL), started_at DESC, name ASC`;
    return await this.db.query<ProcessRow>(sql, [...params]);
  }

  async setStarted(name: string, instanceId: string, generation: number, pid: number, startedAt: number): Promise<void> {
    await this.db.exec(`UPDATE processes
            SET pid = ?, status = 'running', started_at = ?,
                exited_at = NULL, exit_code = NULL, exit_signal = NULL
          WHERE name = ? AND instance_id = ? AND generation = ?`, [pid, startedAt, name, instanceId, generation]);
  }

  async setExited(
    name: string,
    instanceId: string,
    generation: number,
    info: { exit_code: number | null; exit_signal: string | null; exited_at: number; failed: boolean },
  ): Promise<void> {
    await this.db.exec(`UPDATE processes
            SET pid = NULL,
                status = ?,
                exited_at = ?,
                exit_code = ?,
                exit_signal = ?
          WHERE name = ? AND instance_id = ? AND generation = ?`, [info.failed ? "failed" : "exited",
        info.exited_at,
        info.exit_code,
        info.exit_signal,
        name,
        instanceId,
        generation]);
  }

  async remove(name: string): Promise<void> {
    return inWriteTransaction(this.db, async (tx) => {
      await tx.exec(`DELETE FROM process_logs WHERE process_name = ?`, [name]);
      await tx.exec(`DELETE FROM processes WHERE name = ?`, [name]);
    });
  }

  // ─── logs ────────────────────────────────────────────

  async appendLog(input: {
    process_name: string;
    ts: number;
    stream: LogStream;
    level: LogLevel | null;
    line: string;
  }): Promise<void> {
    await this.db.exec(`INSERT INTO process_logs(process_name, ts, stream, level, line)
         VALUES (?, ?, ?, ?, ?)`, [input.process_name, input.ts, input.stream, input.level, input.line]);
  }

  async recentLogs(
    name: string,
    opts: { since_ts?: number; level?: LogLevel; limit?: number } = {},
  ): Promise<ProcessLogRow[]> {
    const where: string[] = ["process_name = ?"];
    const params: DbValue[] = [name];
    if (typeof opts.since_ts === "number") {
      where.push("ts > ?");
      params.push(opts.since_ts);
    }
    if (opts.level) {
      where.push("level = ?");
      params.push(opts.level);
    }
    const limit = Math.min(Math.max(opts.limit ?? 200, 1), 2000);
    const rows = await this.db.query<ProcessLogRow>(`SELECT * FROM process_logs
          WHERE ${where.join(" AND ")}
          ORDER BY ts DESC, id DESC
          LIMIT ?`, [...params, limit]);
    return rows.reverse();
  }

  /** 古いログを GC. process ごとに最新 N 行残す. */
  async trimLogs(name: string, keep = 5000): Promise<number> {
    const info = await this.db.exec(`DELETE FROM process_logs
          WHERE process_name = ?
            AND id NOT IN (
              SELECT id FROM process_logs
               WHERE process_name = ?
               ORDER BY ts DESC, id DESC
               LIMIT ?
            )`, [name, name, keep]);
    return Number(info.changes ?? 0);
  }
}
