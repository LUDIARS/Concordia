/**
 * 本人の入口 POST 用のべき等記録 (owner_entry_receipts) リポジトリ。
 *
 * 同じ (endpoint, request_id) の POST 再送でタスク作成・起動・セッション入力を増やさず
 * 最初の結果を返す (CC-UL-INV-12)。秘密値は保存しない。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";

export interface OwnerEntryReceipt {
  readonly endpoint: string;
  readonly request_id: string;
  readonly status_code: number;
  readonly body: unknown;
  readonly created_at: number;
}

interface OwnerEntryReceiptRow {
  endpoint: string;
  request_id: string;
  status_code: number | string;
  response_json: string;
  created_at: number | string;
}

export class OwnerEntryReceiptsUnavailableError extends Error {
  readonly code = "owner_entry_receipts_unavailable";

  constructor(message = "owner entry receipts store is unavailable", options?: { cause?: unknown }) {
    super(message, options);
    this.name = "OwnerEntryReceiptsUnavailableError";
  }
}

export interface OwnerEntryReceiptsStore {
  find(endpoint: string, requestId: string): Promise<OwnerEntryReceipt | null>;
  save(input: {
    endpoint: string;
    requestId: string;
    statusCode: number;
    body: unknown;
    createdAt: number;
  }): Promise<void>;
}

export class OwnerEntryReceiptsRepository implements OwnerEntryReceiptsStore {
  constructor(private readonly db: DbQueryable) {}

  async find(endpoint: string, requestId: string): Promise<OwnerEntryReceipt | null> {
    try {
      const row = await queryOne<OwnerEntryReceiptRow>(
        this.db,
        `SELECT endpoint, request_id, status_code, response_json, created_at
         FROM owner_entry_receipts
         WHERE endpoint = ? AND request_id = ?`,
        [endpoint, requestId],
      );
      if (!row) return null;
      return {
        endpoint: row.endpoint,
        request_id: row.request_id,
        status_code: Number(row.status_code),
        body: JSON.parse(row.response_json),
        created_at: Number(row.created_at),
      };
    } catch (err) {
      throw new OwnerEntryReceiptsUnavailableError("owner_entry_receipts find failed", { cause: err });
    }
  }

  async save(input: {
    endpoint: string;
    requestId: string;
    statusCode: number;
    body: unknown;
    createdAt: number;
  }): Promise<void> {
    try {
      await this.db.exec(
        `INSERT INTO owner_entry_receipts (endpoint, request_id, status_code, response_json, created_at)
         VALUES (?, ?, ?, ?, ?)
         ON CONFLICT (endpoint, request_id) DO NOTHING`,
        [
          input.endpoint,
          input.requestId,
          Math.floor(input.statusCode),
          JSON.stringify(input.body),
          Math.floor(input.createdAt),
        ],
      );
    } catch (err) {
      throw new OwnerEntryReceiptsUnavailableError("owner_entry_receipts save failed", { cause: err });
    }
  }
}
