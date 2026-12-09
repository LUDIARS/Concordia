// slack_message_map の最小 CRUD。
// (channel_id, ts) ↔ chat_messages.id を保持し、egress は投稿成功後に put、
// reaction_added 受信時に findChatId で元 chat を逆引きしてリアクション
// ワークフロー (👍 → 実装着手 等) に流す。discord_message_map と対の構成。
// schema.ts の slack_message_map が table の正本。

import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";

const nowSec = (): number => Math.floor(Date.now() / 1000);

export interface SlackMessageMapRepo {
  /** Slack 投稿成功後に呼ぶ。既知の chat_messages.id を ts に紐付ける。 */
  put(channelId: string, ts: string, chatMessageId: number): Promise<void>;
  /** reaction_added 受信時に chat_messages.id を逆引きする。未登録なら null。 */
  findChatId(channelId: string, ts: string): Promise<number | null>;
}

export function makeSlackMessageMapRepo(db: DbQueryable): SlackMessageMapRepo {
  return {
    async put(channelId, ts, chatMessageId) {
      await db.exec(
        `INSERT INTO slack_message_map (channel_id, ts, chat_message_id, recorded_at)
         VALUES (?, ?, ?, ?)
         ON CONFLICT(channel_id, ts) DO UPDATE SET chat_message_id = excluded.chat_message_id`,
        [channelId, ts, chatMessageId, nowSec()],
      );
    },
    async findChatId(channelId, ts) {
      const row = await queryOne<{ chat_message_id: number }>(db,
        "SELECT chat_message_id FROM slack_message_map WHERE channel_id = ? AND ts = ?", [channelId, ts]);
      return row?.chat_message_id ?? null;
    },
  };
}
