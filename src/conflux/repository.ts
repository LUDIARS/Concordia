import { dialectOf } from "../db/port/dialect.js";
import { inWriteTransaction, queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import type { BuildJob, HookEvent } from "./models.js";

export interface SpawnReceiptRow {
  fingerprint: string;
  run_id: string;
  enrollment_id: string;
  state: "launching" | "failed" | "uncertain";
  session_id: string | null;
}

export class ConfluxRepository {
  constructor(private readonly db: DbQueryable) {}

  async spawn(key: string): Promise<SpawnReceiptRow | null> {
    return queryOne<SpawnReceiptRow>(this.db, "SELECT * FROM conflux_spawn_receipts WHERE key = ?", [key]);
  }

  async reserveSpawn(key: string, fingerprint: string, runId: string, enrollmentId: string): Promise<boolean> {
    const { changes } = await this.db.exec(`
      INSERT INTO conflux_spawn_receipts (key, fingerprint, run_id, enrollment_id, state)
      VALUES (?, ?, ?, ?, 'launching') ON CONFLICT(key) DO NOTHING
    `, [key, fingerprint, runId, enrollmentId]);
    return changes === 1;
  }

  async finishLaunch(key: string, state: "failed" | "uncertain"): Promise<void> {
    await this.db.exec("UPDATE conflux_spawn_receipts SET state = ? WHERE key = ? AND session_id IS NULL", [state, key]);
  }

  async reconcileSpawn(receipt: SpawnReceiptRow): Promise<{ id: string; status: string } | null> {
    if (receipt.session_id) {
      return await queryOne<{ id: string; status: string }>(this.db, "SELECT id, status FROM sessions WHERE id = ?", [receipt.session_id])
        ?? { id: receipt.session_id, status: "unavailable" };
    }
    const spawnId = dialectOf(this.db).jsonText("metadata", "$.concordia_spawn_id");
    const found = await queryOne<{ id: string; status: string }>(this.db, `
      SELECT id, status FROM sessions WHERE ${spawnId} = ? LIMIT 1
    `, [receipt.enrollment_id]);
    if (found) {
      await this.db.exec("UPDATE conflux_spawn_receipts SET session_id = ? WHERE run_id = ? AND session_id IS NULL",
        [found.id, receipt.run_id]);
    }
    return found;
  }

  /** db: 呼ぶ側のトランザクションに載せるときに渡す (merge return の受付)。 */
  async queueBuild(job: BuildJob, fingerprint: string, now: number, db: DbQueryable = this.db): Promise<string> {
    await db.exec(`
      INSERT INTO conflux_build_jobs (key, fingerprint, request, state, queued_at)
      VALUES (?, ?, ?, 'queued', ?) ON CONFLICT(key) DO NOTHING
    `, [job.dedupe_key, fingerprint, JSON.stringify(job), now]);
    const row = await queryOne<{ fingerprint: string }>(db, "SELECT fingerprint FROM conflux_build_jobs WHERE key = ?", [job.dedupe_key]);
    if (!row) throw new Error("conflux build job vanished after insert");
    return row.fingerprint;
  }

  async claimBuild(): Promise<BuildJob | null> {
    return inWriteTransaction(this.db, async (tx) => {
      const row = await queryOne<{ request: string }>(tx, `
        UPDATE conflux_build_jobs SET state = 'running' WHERE key = (
          SELECT key FROM conflux_build_jobs WHERE state = 'queued' ORDER BY queued_at, key LIMIT 1
        ) RETURNING request
      `);
      if (!row) return null;
      const job = JSON.parse(row.request) as BuildJob;
      await this.recordBuildEvent(tx, job, "running", 1);
      return job;
    });
  }

  async finishBuild(job: BuildJob, state: "succeeded" | "failed", summary?: string): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      const { changes } = await tx.exec("UPDATE conflux_build_jobs SET state = ? WHERE key = ? AND state = 'running'",
        [state, job.dedupe_key]);
      if (changes) await this.recordBuildEvent(tx, job, state, 2, summary);
    });
  }

  async recoverBuilds(): Promise<void> {
    const rows = await this.db.query<{ request: string }>("SELECT request FROM conflux_build_jobs WHERE state = 'running'");
    for (const row of rows) await this.finishBuild(JSON.parse(row.request) as BuildJob, "failed", "Cc stopped before recording the build result");
  }

  async enqueue(event: HookEvent, db: DbQueryable = this.db): Promise<void> {
    await db.exec("INSERT INTO conflux_hook_outbox (key, path, payload) VALUES (?, ?, ?) ON CONFLICT(key) DO NOTHING",
      [event.key, event.path, JSON.stringify(event.payload)]);
  }

  async hasHook(key: string): Promise<boolean> {
    return (await queryOne(this.db, "SELECT 1 FROM conflux_hook_outbox WHERE key = ?", [key])) !== null;
  }

  async buildStatus(key: string): Promise<string | null> {
    const row = await queryOne<{ state: string }>(this.db, "SELECT state FROM conflux_build_jobs WHERE key = ?", [key]);
    return row?.state ?? null;
  }

  async pendingHooks(now: number): Promise<{ key: string; path: string; payload: string; attempts: number }[]> {
    return this.db.query<{ key: string; path: string; payload: string; attempts: number }>(`
      SELECT key, path, payload, attempts FROM conflux_hook_outbox
      WHERE delivered_at IS NULL AND next_attempt <= ? ORDER BY rowid LIMIT 20
    `, [now]);
  }

  async finishHook(key: string, now: number, retry?: number, reason = "transport_error"): Promise<void> {
    if (retry === undefined) {
      await this.db.exec("UPDATE conflux_hook_outbox SET delivered_at = ? WHERE key = ?", [now, key]);
    } else {
      await this.db.exec(`UPDATE conflux_hook_outbox
        SET attempts = attempts + 1, next_attempt = ?, last_failure_at = ?, last_failure_reason = ? WHERE key = ?`,
        [now + retry, now, reason, key]);
    }
  }

  async hookEvidence(): Promise<{ last_success_at: string | null; last_failure_at: string | null; last_failure_reason: string | null }> {
    const latest = await queryOne<{ at: number | null }>(this.db, "SELECT MAX(delivered_at) AS at FROM conflux_hook_outbox");
    const failure = await queryOne<{ at: number; reason: string }>(this.db, `SELECT last_failure_at AS at, last_failure_reason AS reason
      FROM conflux_hook_outbox WHERE last_failure_at IS NOT NULL ORDER BY last_failure_at DESC LIMIT 1`);
    const latestAt = latest?.at ?? null;
    return {
      last_success_at: latestAt === null ? null : new Date(latestAt).toISOString(),
      last_failure_at: failure ? new Date(failure.at).toISOString() : null,
      last_failure_reason: failure?.reason ?? null,
    };
  }

  private async recordBuildEvent(db: DbQueryable, job: BuildJob, state: "running" | "succeeded" | "failed", seq: number,
    failureSummary?: string): Promise<void> {
    // Internal returns have no corresponding Conflux build row to notify.
    if (job.merge_return) return;
    await this.enqueue({
      key: `build:${seq}:${job.dedupe_key}`,
      path: "/api/hooks/build-events",
      payload: { dedupeKey: job.dedupe_key, projectCode: job.projectCode, variantId: job.variantId,
        commit: job.commit, seq, state, ...(failureSummary ? { failureSummary } : {}) },
    }, db);
  }
}
