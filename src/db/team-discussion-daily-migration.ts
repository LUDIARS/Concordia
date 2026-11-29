import type { NumberedMigration } from "./migrator.js";

export const teamDiscussionDailyMigration: NumberedMigration = {
  version: 168,
  name: "team-discussion-daily-notices",
  source: "daily discussion ranges and Discord delivery receipts v1",
  up(db) {
    db.exec(`
      CREATE TABLE team_discussion_daily_ranges (
        guild_id TEXT NOT NULL,
        team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,
        channel_id TEXT NOT NULL,
        day TEXT NOT NULL,
        through_id TEXT NOT NULL,
        delta TEXT NOT NULL,
        PRIMARY KEY(guild_id, team_id, channel_id, day, through_id)
      );
      CREATE TABLE team_discussion_daily_parts (
        guild_id TEXT NOT NULL,
        team_id TEXT NOT NULL REFERENCES teams(id) ON DELETE CASCADE,
        channel_id TEXT NOT NULL,
        day TEXT NOT NULL,
        part INTEGER NOT NULL,
        notice_id TEXT NOT NULL,
        generation INTEGER NOT NULL,
        started_at INTEGER NOT NULL,
        message_id TEXT,
        PRIMARY KEY(guild_id, team_id, channel_id, day, part, notice_id)
      );
    `);
  },
};
