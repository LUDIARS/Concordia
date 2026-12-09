import { inWriteTransaction, queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import { TARGET_WINDOW_MS, TRIGGER_WINDOW_MS, type BreakerConfig, type BreakerReason, type BreakerTarget } from "./circuit-breaker.js";

type StartKind = "external_start" | "managed_start";
type ResultKind = "failure" | "success";
type EventKind = StartKind | ResultKind | "trip" | "reset";

type BreakerRow = BreakerConfig & {
  epoch: number;
  failures: number;
  opened_at: number | null;
  reason: BreakerReason | null;
  project_code: string | null;
  target_key: string | null;
  session_id: string | null;
};

export interface BreakerSnapshot {
  status: "CLOSED" | "OPEN";
  config: BreakerConfig;
  consecutive_failures: number;
  opened_at: number | null;
  reason: BreakerReason | null;
  target: BreakerTarget | null;
}

interface BreakerEvent {
  id: number;
  project_code: string | null;
  target_key: string | null;
  session_id: string | null;
}

type TripEvent = BreakerEvent & { reason: BreakerReason };

export class CircuitBreakerRepository {
  /** db: 口そのもの、 または呼ぶ側のトランザクション。 */
  constructor(private readonly db: DbQueryable) {}

  /** 呼ぶ側のトランザクションの中で使う版。 */
  on(tx: DbQueryable): CircuitBreakerRepository {
    return new CircuitBreakerRepository(tx);
  }

  /** 読み書きに使っている口 (トランザクションの中ならその口)。 */
  get queryable(): DbQueryable {
    return this.db;
  }

  /** 書き込みのトランザクション。 すでにトランザクションの中ならその中で走る。 */
  transaction<T>(run: (repo: CircuitBreakerRepository) => Promise<T>): Promise<T> {
    return inWriteTransaction(this.db, (tx) => run(tx === this.db ? this : new CircuitBreakerRepository(tx)));
  }

  async snapshot(): Promise<BreakerSnapshot> {
    const row = await queryOne<BreakerRow>(this.db, "SELECT * FROM autonomous_loop_breaker WHERE id = 1");
    if (!row) throw new Error("autonomous_loop_breaker row is missing");
    return {
      status: row.opened_at === null ? "CLOSED" : "OPEN",
      config: {
        consecutive_failures: row.consecutive_failures,
        target_oscillation: row.target_oscillation,
        concurrency_limit: row.concurrency_limit,
        trigger_rate_limit: row.trigger_rate_limit,
        cooldown_ms: row.cooldown_ms,
      },
      consecutive_failures: row.failures,
      opened_at: row.opened_at,
      reason: row.reason,
      target: eventTarget(row),
    };
  }

  async updateConfig(config: BreakerConfig): Promise<void> {
    await this.db.exec(`UPDATE autonomous_loop_breaker SET consecutive_failures=?,
      target_oscillation=?, concurrency_limit=?, trigger_rate_limit=?, cooldown_ms=? WHERE id=1`, [
      config.consecutive_failures, config.target_oscillation, config.concurrency_limit,
      config.trigger_rate_limit, config.cooldown_ms,
    ]);
  }

  async trip(reason: BreakerReason, target: BreakerTarget | null, now: number): Promise<void> {
    const result = await this.db.exec(`UPDATE autonomous_loop_breaker SET opened_at=?, reason=?,
      project_code=?, target_key=?, session_id=? WHERE id=1 AND opened_at IS NULL`,
      [now, reason, target?.project_code ?? null, target?.target_key ?? null, target?.session_id ?? null]);
    if (result.changes === 1) await this.insertEvent("trip", target, now, null, reason);
  }

  async reset(now: number): Promise<void> {
    await this.db.exec(`UPDATE autonomous_loop_breaker SET opened_at=NULL, reason=NULL, project_code=NULL,
      target_key=NULL, session_id=NULL, failures=0, epoch=epoch+1 WHERE id=1`);
    await this.insertEvent("reset", null, now);
  }

  async recordStart(kind: StartKind, target: BreakerTarget, now: number, runId?: string): Promise<void> {
    await this.insertEvent(kind, target, now, runId);
  }

  async recordResult(kind: ResultKind, target: BreakerTarget, now: number, runId?: string): Promise<void> {
    await this.insertEvent(kind, target, now, runId);
    await this.db.exec(`UPDATE autonomous_loop_breaker
      SET failures=CASE WHEN ? = 'failure' THEN failures+1 ELSE 0 END WHERE id=1`, [kind]);
  }

  async startOf(runId: string): Promise<BreakerTarget | null> {
    const event = await queryOne<BreakerEvent>(this.db, `SELECT project_code,target_key,session_id
      FROM autonomous_loop_breaker_events WHERE kind='external_start' AND run_id=?`, [runId]);
    return event ? eventTarget(event) : null;
  }

  async resultOf(runId: string): Promise<ResultKind | null> {
    const event = await queryOne<{ kind: ResultKind }>(this.db, `SELECT kind FROM autonomous_loop_breaker_events
      WHERE kind IN ('failure','success') AND run_id=?`, [runId]);
    return event?.kind ?? null;
  }

  async activeExternalRuns(): Promise<number> {
    const row = await queryOne<{ count: number }>(this.db, `SELECT COUNT(*) AS count FROM autonomous_loop_breaker_events AS started
      WHERE started.kind='external_start' AND NOT EXISTS (
        SELECT 1 FROM autonomous_loop_breaker_events AS finished
        WHERE finished.kind IN ('failure','success') AND finished.run_id=started.run_id
      )`);
    return row?.count ?? 0;
  }

  async startCounts(target: BreakerTarget, now: number): Promise<{ targetAttempts: number; totalAttempts: number }> {
    const row = await queryOne<{ targetAttempts: number; totalAttempts: number }>(this.db, `SELECT COUNT(CASE WHEN created_at > ? AND project_code = ? AND target_key = ? THEN 1 END) AS "targetAttempts",
      COUNT(CASE WHEN created_at > ? THEN 1 END) AS "totalAttempts"
      FROM autonomous_loop_breaker_events
      WHERE epoch=(SELECT epoch FROM autonomous_loop_breaker WHERE id=1)
        AND kind IN ('external_start','managed_start') AND created_at > ? AND created_at <= ?`,
      [now - TARGET_WINDOW_MS, target.project_code, target.target_key, now - TRIGGER_WINDOW_MS, now - TARGET_WINDOW_MS, now]);
    return { targetAttempts: (row?.targetAttempts ?? 0) + 1, totalAttempts: (row?.totalAttempts ?? 0) + 1 };
  }

  async nextAlert(): Promise<{ id: number; reason: BreakerReason; target: BreakerTarget | null } | null> {
    const event = await queryOne<TripEvent>(this.db, `SELECT id,reason,project_code,target_key,session_id FROM autonomous_loop_breaker_events
      WHERE kind='trip' AND notified_at IS NULL ORDER BY id LIMIT 1`);
    return event ? { id: event.id, reason: event.reason, target: eventTarget(event) } : null;
  }

  async markAlertDelivered(id: number, now: number): Promise<void> {
    await this.db.exec("UPDATE autonomous_loop_breaker_events SET notified_at=? WHERE id=? AND notified_at IS NULL", [now, id]);
  }

  private async insertEvent(kind: EventKind, target: BreakerTarget | null, now: number, runId?: string | null, reason?: BreakerReason): Promise<void> {
    await this.db.exec(`INSERT INTO autonomous_loop_breaker_events (epoch,kind,run_id,project_code,target_key,session_id,reason,created_at)
      VALUES ((SELECT epoch FROM autonomous_loop_breaker WHERE id=1),?,?,?,?,?,?,?)`,
      [kind, runId ?? null, target?.project_code ?? null, target?.target_key ?? null, target?.session_id ?? null, reason ?? null, now]);
  }
}

function eventTarget(row: Pick<BreakerRow, "project_code" | "target_key" | "session_id">): BreakerTarget | null {
  if (row.project_code === null || row.target_key === null) return null;
  return { project_code: row.project_code, target_key: row.target_key, session_id: row.session_id };
}
