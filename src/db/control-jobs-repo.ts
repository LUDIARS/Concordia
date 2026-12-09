import { randomUUID } from "node:crypto";
import { queryOne } from "./port/db-port.js";
import type { DbPort, DbQueryable } from "./port/types.js";

export type ControlJobStatus = "queued" | "running" | "succeeded" | "failed";
export type ProcessRole = "lictor" | "agent-client" | "orphan";

export interface StopProcessTreePayload {
  pid: number;
  source: string;
  sessionId: string | null;
  role: ProcessRole;
  expectedCommand: string | null;
}

export interface ControlJobRow {
  id: string;
  kind: "stop_process_tree";
  payload_json: string;
  dedupe_key: string;
  status: ControlJobStatus;
  attempts: number;
  max_attempts: number;
  available_at: number;
  lease_owner: string | null;
  lease_expires_at: number | null;
  result_json: string | null;
  last_error: string | null;
  created_at: number;
  updated_at: number;
  finished_at: number | null;
  expires_at: number;
}

export interface EnqueuedControlJob {
  id: string;
  deduplicated: boolean;
}

export interface EnqueueStopProcessInput extends StopProcessTreePayload {
  dedupeKey?: string;
  maxAttempts?: number;
  ttlMs?: number;
}

const DEFAULT_TTL_MS = 5 * 60_000;

/**
 * Persistent, lease-based queue shared by Concordia core and control-worker.
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。 取り出しと積み込みは書き込みのトランザクションで行い、
 * 2 つのプロセスが同じジョブを取らないようにする。
 */
export class ControlJobsRepo {
  constructor(private readonly db: DbPort) {}

  async enqueueStopProcess(input: EnqueueStopProcessInput, now = Date.now()): Promise<EnqueuedControlJob> {
    if (!Number.isInteger(input.pid) || input.pid <= 0) {
      throw new Error(`invalid pid: ${input.pid}`);
    }
    const dedupeKey = input.dedupeKey ?? [
      "stop_process_tree",
      input.sessionId ?? "none",
      input.role,
      input.pid,
    ].join(":");
    const payload: StopProcessTreePayload = {
      pid: input.pid,
      source: input.source,
      sessionId: input.sessionId,
      role: input.role,
      expectedCommand: input.expectedCommand,
    };
    const id = randomUUID();
    return this.db.transaction(async (tx): Promise<EnqueuedControlJob> => {
      const active = await queryOne<{ id: string }>(
        tx,
        `SELECT id FROM control_jobs
         WHERE dedupe_key = ? AND status IN ('queued', 'running')
         LIMIT 1`,
        [dedupeKey],
      );
      if (active) return { id: active.id, deduplicated: true };
      await tx.exec(
        `INSERT INTO control_jobs(
           id, kind, payload_json, dedupe_key, status, attempts, max_attempts,
           available_at, created_at, updated_at, expires_at
         ) VALUES (?, 'stop_process_tree', ?, ?, 'queued', 0, ?, ?, ?, ?, ?)`,
        [
          id,
          JSON.stringify(payload),
          dedupeKey,
          Math.max(1, input.maxAttempts ?? 3),
          now,
          now,
          now,
          now + Math.max(1_000, input.ttlMs ?? DEFAULT_TTL_MS),
        ],
      );
      return { id, deduplicated: false };
    });
  }

  async claimNext(owner: string, leaseMs: number, now = Date.now()): Promise<ControlJobRow | null> {
    return this.db.transaction(async (tx): Promise<ControlJobRow | null> => {
      await tx.exec(
        `UPDATE control_jobs
         SET status = 'queued', lease_owner = NULL, lease_expires_at = NULL,
             available_at = ?, updated_at = ?, last_error = COALESCE(last_error, 'worker lease expired')
         WHERE status = 'running' AND lease_expires_at <= ? AND attempts < max_attempts`,
        [now, now, now],
      );
      await tx.exec(
        `UPDATE control_jobs
         SET status = 'failed', lease_owner = NULL, lease_expires_at = NULL,
             finished_at = ?, updated_at = ?, last_error = COALESCE(last_error, 'worker lease expired after final attempt')
         WHERE status = 'running' AND lease_expires_at <= ? AND attempts >= max_attempts`,
        [now, now, now],
      );

      const candidate = await queryOne<{ id: string }>(
        tx,
        `SELECT id FROM control_jobs
         WHERE status = 'queued' AND available_at <= ?
         ORDER BY created_at ASC, id ASC
         LIMIT 1`,
        [now],
      );
      if (!candidate) return null;
      const changed = await tx.exec(
        `UPDATE control_jobs
         SET status = 'running', attempts = attempts + 1,
             lease_owner = ?, lease_expires_at = ?, updated_at = ?
         WHERE id = ? AND status = 'queued'`,
        [owner, now + Math.max(1_000, leaseMs), now, candidate.id],
      );
      if (changed.changes !== 1) return null;
      return findById(tx, candidate.id);
    });
  }

  async markSucceeded(id: string, owner: string, result: unknown, now = Date.now()): Promise<boolean> {
    const changed = await this.db.exec(
      `UPDATE control_jobs
       SET status = 'succeeded', result_json = ?, last_error = NULL,
           lease_owner = NULL, lease_expires_at = NULL, finished_at = ?, updated_at = ?
       WHERE id = ? AND status = 'running' AND lease_owner = ?`,
      [JSON.stringify(result) ?? null, now, now, id, owner],
    );
    return changed.changes === 1;
  }

  async markFailed(
    id: string,
    owner: string,
    error: string,
    options: { retryable: boolean; retryDelayMs?: number },
    now = Date.now(),
  ): Promise<boolean> {
    return this.db.transaction(async (tx) => {
      const row = await findById(tx, id);
      if (!row || row.status !== "running" || row.lease_owner !== owner) return false;
      const retry = options.retryable && row.attempts < row.max_attempts && now < row.expires_at;
      const message = error.slice(0, 2_000);
      const result = retry
        ? await tx.exec(
          `UPDATE control_jobs
           SET status = 'queued', available_at = ?, last_error = ?,
               lease_owner = NULL, lease_expires_at = NULL, updated_at = ?
           WHERE id = ? AND status = 'running' AND lease_owner = ?`,
          [now + Math.max(0, options.retryDelayMs ?? 1_000), message, now, id, owner],
        )
        : await tx.exec(
          `UPDATE control_jobs
           SET status = 'failed', last_error = ?, lease_owner = NULL,
               lease_expires_at = NULL, finished_at = ?, updated_at = ?
           WHERE id = ? AND status = 'running' AND lease_owner = ?`,
          [message, now, now, id, owner],
        );
      return result.changes === 1;
    });
  }

  async findById(id: string): Promise<ControlJobRow | null> {
    return findById(this.db, id);
  }
}

function findById(db: DbQueryable, id: string): Promise<ControlJobRow | null> {
  return queryOne<ControlJobRow>(db, `SELECT * FROM control_jobs WHERE id = ?`, [id]);
}
