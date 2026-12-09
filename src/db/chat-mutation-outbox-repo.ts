import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface ChatMutationOutboxRow {
  id: number;
  method: string;
  path: string;
  body_json: string | null;
  attempts: number;
  last_error: string | null;
  created_at: number;
  updated_at: number;
}

export class ChatMutationOutboxRepo {
  constructor(private readonly db: DbQueryable) {}

  async enqueue(input: { method: string; path: string; bodyJson: string | null }, now = Date.now()): Promise<number> {
    const row = await queryOne<{ id: number }>(this.db,
      `INSERT INTO chat_mutation_outbox(method, path, body_json, created_at, updated_at)
       VALUES (?, ?, ?, ?, ?) RETURNING id`,
      [input.method, input.path, input.bodyJson, now, now],
    );
    if (!row) throw new Error("chat_mutation_outbox insert returned no row");
    return Number(row.id);
  }

  async list(limit = 50): Promise<ChatMutationOutboxRow[]> {
    return await this.db.query<ChatMutationOutboxRow>(
      `SELECT * FROM chat_mutation_outbox ORDER BY created_at ASC, id ASC LIMIT ?`,
      [Math.max(1, Math.min(500, limit))],
    );
  }

  async remove(id: number): Promise<void> {
    await this.db.exec(`DELETE FROM chat_mutation_outbox WHERE id = ?`, [id]);
  }

  async markAttempt(id: number, error: string, now = Date.now()): Promise<void> {
    await this.db.exec(
      `UPDATE chat_mutation_outbox
       SET attempts = attempts + 1, last_error = ?, updated_at = ?
       WHERE id = ?`,
      [error.slice(0, 1000), now, id],
    );
  }
}
