import type { Database } from "better-sqlite3";

export interface DiscussionQuestionPost {
  id: string;
  channelId: string;
  teamId: string;
  text: string;
  mentionsBot: boolean;
}

const REPLY_COOLDOWN_MS = 60_000;

export function discussionAnswerRepository(db: Database) {
  const reserve = db.prepare(`INSERT INTO team_discussion_answer_receipts(message_id, channel_id, team_id)
    VALUES (?, ?, ?) ON CONFLICT(message_id) DO NOTHING`);
  const recent = db.prepare(`SELECT 1 FROM team_discussion_answer_receipts WHERE channel_id=? AND attempted_at>? LIMIT 1`);
  const attempt = db.prepare(`UPDATE team_discussion_answer_receipts SET attempted_at=?
    WHERE message_id=? AND attempted_at IS NULL AND NOT EXISTS (
      SELECT 1 FROM team_discussion_answer_receipts WHERE channel_id=? AND attempted_at>?
    )`);
  const confirm = db.prepare(`UPDATE team_discussion_answer_receipts SET reply_id=? WHERE message_id=? AND attempted_at IS NOT NULL`);
  return {
    reserve(post: DiscussionQuestionPost): boolean {
      return reserve.run(post.id, post.channelId, post.teamId).changes === 1;
    },
    coolingDown(channelId: string, now: number): boolean {
      return recent.get(channelId, now - REPLY_COOLDOWN_MS) !== undefined;
    },
    beginSend(post: DiscussionQuestionPost, now: number): boolean {
      return attempt.run(now, post.id, post.channelId, now - REPLY_COOLDOWN_MS).changes === 1;
    },
    confirm(messageId: string, replyId: string): void {
      confirm.run(replyId, messageId);
    },
  };
}
