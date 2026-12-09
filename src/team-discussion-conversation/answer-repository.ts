import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";

export interface DiscussionQuestionPost {
  id: string;
  channelId: string;
  teamId: string;
  text: string;
  mentionsBot: boolean;
}

const REPLY_COOLDOWN_MS = 60_000;

export function discussionAnswerRepository(db: DbQueryable) {
  return {
    async reserve(post: DiscussionQuestionPost): Promise<boolean> {
      return (await db.exec(`INSERT INTO team_discussion_answer_receipts(message_id, channel_id, team_id)
    VALUES (?, ?, ?) ON CONFLICT(message_id) DO NOTHING`, [post.id, post.channelId, post.teamId])).changes === 1;
    },
    async sendDelay(channelId: string, now: number): Promise<number> {
      const last = await queryOne<{ attempted_at: number }>(db, `
    SELECT attempted_at FROM team_discussion_answer_receipts
    WHERE channel_id=? AND attempted_at>? ORDER BY attempted_at DESC LIMIT 1`, [channelId, now - REPLY_COOLDOWN_MS]);
      return last ? last.attempted_at + REPLY_COOLDOWN_MS - now : 0;
    },
    async beginSend(post: DiscussionQuestionPost, now: number): Promise<boolean> {
      return (await db.exec(`UPDATE team_discussion_answer_receipts SET attempted_at=?
    WHERE message_id=? AND attempted_at IS NULL AND NOT EXISTS (
      SELECT 1 FROM team_discussion_answer_receipts WHERE channel_id=? AND attempted_at>?
    )`, [now, post.id, post.channelId, now - REPLY_COOLDOWN_MS])).changes === 1;
    },
    async confirm(messageId: string, replyId: string): Promise<void> {
      await db.exec(`UPDATE team_discussion_answer_receipts SET reply_id=? WHERE message_id=? AND attempted_at IS NOT NULL`, [replyId, messageId]);
    },
  };
}
