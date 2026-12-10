import type { NumberedMigration } from "./migrator.js";

export const teamGoalAnnouncementMigration: NumberedMigration = {
  version: 182,
  name: "team-goal-announcements",
  source: "durable reservations and Discord message receipts for team goal announcements",
  up(db) {
    db.exec(`CREATE TABLE team_goal_announcements (
      guild_id TEXT NOT NULL,
      team_id TEXT NOT NULL,
      request_key TEXT NOT NULL,
      fingerprint TEXT NOT NULL,
      message_id TEXT,
      PRIMARY KEY (guild_id, team_id, request_key)
    )`);
  },
};
