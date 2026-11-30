import type { NumberedMigration } from "./migrator.js";

export const teamDiscussionAnswerMigration: NumberedMigration = {
  version: 169,
  name: "team-discussion-answer-receipts",
  source: "live discussion reply claims and send receipts v1",
  up(db) {
    db.exec(`
      CREATE TABLE team_discussion_answer_receipts (
        message_id TEXT PRIMARY KEY,
        channel_id TEXT NOT NULL,
        team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,
        attempted_at INTEGER,
        reply_id TEXT
      );
      CREATE INDEX idx_team_discussion_answer_channel_attempt
        ON team_discussion_answer_receipts(channel_id, attempted_at) WHERE attempted_at IS NOT NULL;
    `);
  },
};
