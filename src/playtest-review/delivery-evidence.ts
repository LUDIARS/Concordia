import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import type { PlaytestReviewOutcome } from "./handle-playtest-review.js";

/** Latest observed delivery success and failure, independent of the recent run dedupe cache. */
export class PlaytestDeliveryEvidence {
  constructor(private readonly db: DbQueryable, private readonly now: () => Date = () => new Date()) {}

  async record(outcome: PlaytestReviewOutcome): Promise<void> {
    if (outcome.duplicate || outcome.unconfigured) return;
    const success = outcome.delivered.length > 0 || (outcome.tabula !== null && "url" in outcome.tabula);
    const failures = [
      ...(outcome.failed.length ? ["チャット配送失敗"] : []),
      ...(outcome.video?.failed.length ? ["動画添付失敗"] : []),
      ...(outcome.tabula && "error" in outcome.tabula ? ["Tabula 投稿失敗"] : []),
    ];
    const at = this.now().toISOString();
    await this.db.exec(`UPDATE playtest_delivery_evidence SET
      last_success_at = COALESCE(?, last_success_at),
      last_failure_at = COALESCE(?, last_failure_at),
      last_failure_reason = COALESCE(?, last_failure_reason)
      WHERE id = 1`, [success ? at : null, failures.length ? at : null, failures.join(" / ") || null]);
  }

  async read(): Promise<{ last_success_at: string | null; last_failure_at: string | null; last_failure_reason: string | null }> {
    return (await queryOne<Awaited<ReturnType<PlaytestDeliveryEvidence["read"]>>>(this.db, "SELECT last_success_at, last_failure_at, last_failure_reason FROM playtest_delivery_evidence WHERE id = 1"))
      ?? { last_success_at: null, last_failure_at: null, last_failure_reason: null };
  }
}
