import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/db-port.js";

/**
 * Test Forum 詳細レポートの配送受領台帳 (migration 107)。
 *
 * 受領印を Discord 投稿へ表示しないため、配送済みかどうかは Cc が正本として持つ。
 * pending は送信を始めたが応答で確定できていない行で、次の配送前にスレッド履歴と照合する。
 */
export interface DiscordReviewReportReceiptRow {
  report_key: string;
  state: "pending" | "delivered";
  message_id: string | null;
  /** epoch ミリ秒。 pending では送信を始めた時刻。 */
  attempted_at: number;
}

export interface DiscordReviewReportReceiptsRepo {
  list(threadId: string): Promise<DiscordReviewReportReceiptRow[]>;
  /** 旧版 footer 受領印の取り込みを完了したスレッドか。 */
  hasImportedLegacyReceipts(threadId: string): Promise<boolean>;
  /** 旧受領印で配送済みと確認した鍵と取り込み完了を 1 transaction で記録する。 */
  importLegacyReceipts(threadId: string, reportKeys: readonly string[]): Promise<void>;
  /** 送信直前の記録。 配送済みの行は pending へ戻さない。 */
  markPending(threadId: string, reportKey: string, attemptedAtMs: number): Promise<void>;
  markDelivered(threadId: string, reportKey: string, messageId: string | null): Promise<void>;
  /** 届いていないと照合できた pending を捨てる。 配送済みの行は消さない。 */
  forgetPending(threadId: string, reportKey: string): Promise<void>;
}

const INSERT_DELIVERED = `INSERT INTO discord_review_report_receipts
       (scope, thread_id, report_key, state, message_id, attempted_at)
     VALUES (?, ?, ?, 'delivered', ?, ?)
     ON CONFLICT(scope, thread_id, report_key) DO UPDATE
       SET state = 'delivered',
           message_id = COALESCE(excluded.message_id, discord_review_report_receipts.message_id)`;

export function makeDiscordReviewReportReceiptsRepo(
  db: DbQueryable,
  scope = "",
  nowMs: () => number = () => Date.now(),
): DiscordReviewReportReceiptsRepo {
  return {
    async list(threadId) {
      return await db.query<DiscordReviewReportReceiptRow>(
        `SELECT report_key, state, message_id, attempted_at
           FROM discord_review_report_receipts
          WHERE scope = ? AND thread_id = ?
          ORDER BY attempted_at, report_key`,
        [scope, threadId],
      );
    },
    async hasImportedLegacyReceipts(threadId) {
      const rows = await db.query(
        "SELECT 1 AS found FROM discord_review_report_threads WHERE scope = ? AND thread_id = ?",
        [scope, threadId],
      );
      return rows.length > 0;
    },
    async importLegacyReceipts(threadId, reportKeys) {
      const at = nowMs();
      await inWriteTransaction(db, async (tx) => {
        for (const reportKey of reportKeys) await tx.exec(INSERT_DELIVERED, [scope, threadId, reportKey, null, at]);
        await tx.exec(
          `INSERT INTO discord_review_report_threads (scope, thread_id, legacy_receipts_imported_at)
           VALUES (?, ?, ?)
           ON CONFLICT(scope, thread_id) DO NOTHING`,
          [scope, threadId, at],
        );
      });
    },
    async markPending(threadId, reportKey, attemptedAtMs) {
      await db.exec(
        `INSERT INTO discord_review_report_receipts
           (scope, thread_id, report_key, state, message_id, attempted_at)
         VALUES (?, ?, ?, 'pending', NULL, ?)
         ON CONFLICT(scope, thread_id, report_key) DO UPDATE
           SET attempted_at = excluded.attempted_at
         WHERE discord_review_report_receipts.state = 'pending'`,
        [scope, threadId, reportKey, attemptedAtMs],
      );
    },
    async markDelivered(threadId, reportKey, messageId) {
      await db.exec(INSERT_DELIVERED, [scope, threadId, reportKey, messageId, nowMs()]);
    },
    async forgetPending(threadId, reportKey) {
      await db.exec(
        `DELETE FROM discord_review_report_receipts
          WHERE scope = ? AND thread_id = ? AND report_key = ? AND state = 'pending'`,
        [scope, threadId, reportKey],
      );
    },
  };
}
