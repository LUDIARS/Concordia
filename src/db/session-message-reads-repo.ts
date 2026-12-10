/**
 * `session_message_reads` — ブラウザ client (`client_id`, ローカル生成 UUID) ごとの
 * 既読位置 (spec/feature/session-message-layer.md §3.4)。 未読状態はセッション全体では
 * なく client 単位。
 */

import { dialectOf } from "./port/dialect.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface SessionMessageReadRow {
  client_id: string;
  session_id: string;
  last_read_id: number;
  updated_at: number;
}

export class SessionMessageReadsRepo {
  constructor(private readonly db: DbQueryable) {}

  async upsert(client_id: string, session_id: string, last_read_id: number, updated_at: number): Promise<void> {
    await this.db.exec(
        `INSERT INTO session_message_reads(client_id, session_id, last_read_id, updated_at)
         VALUES (?, ?, ?, ?)
         ON CONFLICT(client_id, session_id) DO UPDATE SET
           last_read_id = ${dialectOf(this.db).greater("session_message_reads.last_read_id", "excluded.last_read_id")},
           updated_at = excluded.updated_at`,
      [client_id, session_id, last_read_id, updated_at],
    );
  }

  get(client_id: string, session_id: string): Promise<SessionMessageReadRow | null> {
    return queryOne<SessionMessageReadRow>(
      this.db,
      `SELECT client_id, session_id, last_read_id, updated_at
         FROM session_message_reads WHERE client_id = ? AND session_id = ?`,
      [client_id, session_id],
    );
  }
}
