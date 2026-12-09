/**
 * External delivery identifiers for canonical session messages.
 *
 * A message has at most one current representation per platform.  The egress
 * adapter uses this mapping to turn canonical `update` events into platform
 * edits instead of creating another post.
 */

import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface SessionMessageDeliveryRepo {
  findExternalId(messageId: number, platform: string): Promise<string | null>;
  put(input: { message_id: number; platform: string; external_id: string; ts: number }): Promise<void>;
}

export function makeSessionMessageDeliveryRepo(db: DbQueryable): SessionMessageDeliveryRepo {
  return {
    async findExternalId(messageId, platform) {
      const row = await queryOne<{ external_id: string }>(
        db, "SELECT external_id FROM session_message_delivery WHERE message_id = ? AND platform = ?", [messageId, platform],
      );
      return row?.external_id ?? null;
    },
    async put(input) {
      await db.exec(
          `INSERT INTO session_message_delivery(message_id, platform, external_id, ts)
           VALUES (?, ?, ?, ?)
           ON CONFLICT(message_id, platform) DO UPDATE SET
             external_id = excluded.external_id,
             ts = excluded.ts`,
        [input.message_id, input.platform, input.external_id, input.ts],
      );
    },
  };
}
