/**
 * federation_outbox — 拠点別の切断中イベントキュー (本社側)。
 *
 * seq (AUTOINCREMENT) の昇順配送で順序を保証する。拠点は受領済み最大 seq を
 * ack し、本社は当該拠点の seq 以下を削除する。
 *
 * 上限 (行数 + TTL) を持ち、超過は最古から破棄する (spec 障害モード
 * 「長時間切断でキュー溢れ」)。破棄件数は enqueue の戻り値で返し、呼び出し側が
 * エラーチャンネル通知 (reportError) する。
 */

import { inWriteTransaction, queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface FederationOutboxRow {
  seq: number;
  site_id: string;
  payload: string;
  created_at: number;
}

export interface FederationOutboxLimits {
  maxRows: number;
  ttlSec: number;
}

export interface FederationOutboxRepo {
  /** payload は JSON 文字列化して保存。戻り値 dropped は上限/TTL で破棄した行数。 */
  enqueue(siteId: string, payload: unknown): Promise<{ seq: number; dropped: number }>;
  listPending(siteId: string, afterSeq: number, limit: number): Promise<FederationOutboxRow[]>;
  /** seq 以下を受領済みとして削除。 */
  ackUpTo(siteId: string, seq: number): Promise<number>;
  pendingCount(siteId: string): Promise<number>;
}

export function makeFederationOutboxRepo(
  db: DbQueryable,
  limits: FederationOutboxLimits,
  nowSec: () => number = () => Math.floor(Date.now() / 1000),
): FederationOutboxRepo {
  async function prune(tx: DbQueryable, siteId: string, now: number): Promise<number> {
    const cutoff = now - limits.ttlSec;
    const oldest = await queryOne<{ created_at: number }>(tx,
      "SELECT created_at FROM federation_outbox WHERE site_id = ? ORDER BY seq LIMIT 1", [siteId]);
    const ttlChanges = oldest && oldest.created_at < cutoff
      ? (await tx.exec("DELETE FROM federation_outbox WHERE site_id = ? AND created_at < ?", [siteId, cutoff])).changes
      : 0;
    const overflow = await tx.exec(
      `DELETE FROM federation_outbox WHERE site_id = ? AND seq <= COALESCE(
         (SELECT seq FROM federation_outbox WHERE site_id = ? ORDER BY seq DESC LIMIT 1 OFFSET ?), -1
       )`,
      [siteId, siteId, limits.maxRows],
    );
    return ttlChanges + overflow.changes;
  }

  return {
    enqueue(siteId, payload) {
      // 積むのと上限・期限での間引きを 1 つの書き込みのトランザクションで行う。
      return inWriteTransaction(db, async (tx) => {
        const inserted = await queryOne<{ seq: number }>(tx,
          "INSERT INTO federation_outbox (site_id, payload, created_at) VALUES (?, ?, ?) RETURNING seq",
          [siteId, JSON.stringify(payload ?? null), nowSec()]);
        const dropped = await prune(tx, siteId, nowSec());
        return { seq: Number(inserted?.seq ?? 0), dropped };
      });
    },
    listPending(siteId, afterSeq, limit) {
      return db.query<FederationOutboxRow>(
        "SELECT * FROM federation_outbox WHERE site_id = ? AND seq > ? ORDER BY seq LIMIT ?",
        [siteId, afterSeq, limit],
      );
    },
    async ackUpTo(siteId, seq) {
      return (await db.exec("DELETE FROM federation_outbox WHERE site_id = ? AND seq <= ?", [siteId, seq])).changes;
    },
    async pendingCount(siteId) {
      const row = await queryOne<{ n: number }>(db, "SELECT COUNT(*) AS n FROM federation_outbox WHERE site_id = ?", [siteId]);
      return row?.n ?? 0;
    },
  };
}
