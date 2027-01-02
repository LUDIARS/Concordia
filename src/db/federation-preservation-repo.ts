/**
 * 連合の情報保全台帳 (migration 192、運営エンジン項目 2)。
 *
 * 本社 Cc が止まっても、拠点 (ランナー) 側で受け取ったもの・送ろうとしたものを
 * 失わないための 3 台帳。価値 UX-CC-W5 / UX-CC-S3、不変条件 CC-INV-03
 * (依頼同一性・重複防止・結果照合)。
 *
 * - site inbox: 本社 event を ack 前に永続化。処理済み seq の再送は ack のみ。
 * - site outbox: egress / mirror-open を送信前に永続化。再接続後に同じ
 *   request_id で再送する。結果が返れば行を消す。
 * - hq receipts: 本社の受領台帳。同じ依頼は 1 回だけ実行し、再送には
 *   保存した結果を返す。実行中に落ちた行 (`executing`) は再実行せず
 *   結果不明として返す (二重投稿防止。照合は台帳の行で行う)。
 *
 * 保持期間: 処理済み inbox と完了 receipts は 30 日で間引く (再送が届く
 * 現実的な窓より十分長く、無制限に溜めない)。未処理・未完了の行は消さない。
 */

import { createHash } from "node:crypto";
import { inWriteTransaction, queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export type FederationPreservationKind = "egress" | "mirror-open";

const RETENTION_SEC = 30 * 24 * 3600;

export interface FederationSiteInboxRow {
  seq: number;
  payload: string;
  received_at: number;
  processed_at: number | null;
  attempts: number;
  last_error: string | null;
}

export interface FederationSiteOutboxRow {
  request_id: string;
  kind: FederationPreservationKind;
  frame: string;
  state: "pending" | "unknown";
  attempts: number;
  last_error: string | null;
  created_at: number;
  updated_at: number;
}

export type FederationHqClaim =
  /** 初めての依頼。呼び出し側が実行し、結果を completeReceipt で保存する。 */
  | { kind: "claimed" }
  /** 実行済み。保存した結果をそのまま返す (再実行しない)。 */
  | { kind: "completed"; result: string }
  /** 実行中に本社が落ちた等で結果不明。再実行せず、結果不明として返す。 */
  | { kind: "unknown" }
  /** 同じ request_id で中身が違う。実行しない。 */
  | { kind: "conflict" };

export interface FederationPreservationRepo {
  /**
   * 本社 event を永続化する。戻り値 `processed` が true なら処理済みの再送
   * (ack だけ返して再処理しない)。false なら未処理 (新規 or 前回失敗)。
   */
  recordInbox(seq: number, payload: unknown): Promise<{ processed: boolean }>;
  listUnprocessedInbox(limit: number): Promise<FederationSiteInboxRow[]>;
  markInboxProcessed(seq: number): Promise<void>;
  markInboxFailed(seq: number, error: string): Promise<void>;

  /** 送信前に依頼を永続化する。同じ request_id の再登録は既存行を保つ。 */
  recordOutbox(requestId: string, kind: FederationPreservationKind, frame: unknown): Promise<void>;
  listOutbox(limit: number): Promise<FederationSiteOutboxRow[]>;
  markOutboxAttempt(requestId: string): Promise<void>;
  markOutboxUnknown(requestId: string, error: string): Promise<void>;
  /** 結果が返った依頼を消す。 */
  completeOutbox(requestId: string): Promise<void>;

  /**
   * 本社: 依頼の実行権を取る。payload は依頼フレーム全体 (同一性照合用に
   * ハッシュだけ保存し、本文は台帳に残さない)。
   */
  claimReceipt(siteId: string, kind: FederationPreservationKind, requestId: string, payload: unknown): Promise<FederationHqClaim>;
  completeReceipt(siteId: string, kind: FederationPreservationKind, requestId: string, result: unknown): Promise<void>;
}

function payloadHash(payload: unknown): string {
  return createHash("sha256").update(JSON.stringify(payload ?? null), "utf8").digest("hex");
}

export function makeFederationPreservationRepo(
  db: DbQueryable,
  nowSec: () => number = () => Math.floor(Date.now() / 1000),
): FederationPreservationRepo {
  async function prune(tx: DbQueryable, now: number): Promise<void> {
    const cutoff = now - RETENTION_SEC;
    await tx.exec(
      "DELETE FROM federation_site_inbox WHERE processed_at IS NOT NULL AND processed_at < ?",
      [cutoff],
    );
    await tx.exec(
      "DELETE FROM federation_hq_receipts WHERE state = 'completed' AND updated_at < ?",
      [cutoff],
    );
  }

  return {
    recordInbox(seq, payload) {
      return inWriteTransaction(db, async (tx) => {
        const now = nowSec();
        await prune(tx, now);
        await tx.exec(
          "INSERT OR IGNORE INTO federation_site_inbox (seq, payload, received_at) VALUES (?, ?, ?)",
          [seq, JSON.stringify(payload ?? null), now],
        );
        const row = await queryOne<{ processed_at: number | null }>(
          tx, "SELECT processed_at FROM federation_site_inbox WHERE seq = ?", [seq],
        );
        return { processed: row?.processed_at != null };
      });
    },
    listUnprocessedInbox(limit) {
      return db.query<FederationSiteInboxRow>(
        "SELECT * FROM federation_site_inbox WHERE processed_at IS NULL ORDER BY seq LIMIT ?",
        [limit],
      );
    },
    async markInboxProcessed(seq) {
      await db.exec(
        "UPDATE federation_site_inbox SET processed_at = ?, attempts = attempts + 1, last_error = NULL WHERE seq = ?",
        [nowSec(), seq],
      );
    },
    async markInboxFailed(seq, error) {
      await db.exec(
        "UPDATE federation_site_inbox SET attempts = attempts + 1, last_error = ? WHERE seq = ?",
        [error.slice(0, 500), seq],
      );
    },

    async recordOutbox(requestId, kind, frame) {
      const now = nowSec();
      await db.exec(
        `INSERT OR IGNORE INTO federation_site_outbox
           (request_id, kind, frame, state, created_at, updated_at)
         VALUES (?, ?, ?, 'pending', ?, ?)`,
        [requestId, kind, JSON.stringify(frame ?? null), now, now],
      );
    },
    listOutbox(limit) {
      return db.query<FederationSiteOutboxRow>(
        "SELECT * FROM federation_site_outbox ORDER BY created_at, request_id LIMIT ?",
        [limit],
      );
    },
    async markOutboxAttempt(requestId) {
      await db.exec(
        "UPDATE federation_site_outbox SET attempts = attempts + 1, updated_at = ? WHERE request_id = ?",
        [nowSec(), requestId],
      );
    },
    async markOutboxUnknown(requestId, error) {
      await db.exec(
        "UPDATE federation_site_outbox SET state = 'unknown', last_error = ?, updated_at = ? WHERE request_id = ?",
        [error.slice(0, 500), nowSec(), requestId],
      );
    },
    async completeOutbox(requestId) {
      await db.exec("DELETE FROM federation_site_outbox WHERE request_id = ?", [requestId]);
    },

    claimReceipt(siteId, kind, requestId, payload) {
      return inWriteTransaction(db, async (tx) => {
        const now = nowSec();
        await prune(tx, now);
        const hash = payloadHash(payload);
        const inserted = await tx.exec(
          `INSERT OR IGNORE INTO federation_hq_receipts
             (site_id, kind, request_id, payload_hash, state, created_at, updated_at)
           VALUES (?, ?, ?, ?, 'executing', ?, ?)`,
          [siteId, kind, requestId, hash, now, now],
        );
        if (inserted.changes > 0) return { kind: "claimed" as const };
        const row = await queryOne<{ payload_hash: string; state: string; result: string | null }>(
          tx,
          "SELECT payload_hash, state, result FROM federation_hq_receipts WHERE site_id = ? AND kind = ? AND request_id = ?",
          [siteId, kind, requestId],
        );
        if (!row) return { kind: "unknown" as const };
        if (row.payload_hash !== hash) return { kind: "conflict" as const };
        if (row.state === "completed" && row.result != null) {
          return { kind: "completed" as const, result: row.result };
        }
        return { kind: "unknown" as const };
      });
    },
    async completeReceipt(siteId, kind, requestId, result) {
      await db.exec(
        `UPDATE federation_hq_receipts
           SET state = 'completed', result = ?, updated_at = ?
         WHERE site_id = ? AND kind = ? AND request_id = ?`,
        [JSON.stringify(result ?? null), nowSec(), siteId, kind, requestId],
      );
    },
  };
}
