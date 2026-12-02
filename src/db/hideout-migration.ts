import type { NumberedMigration } from "./migrator.js";

export const hideoutMigration: NumberedMigration = {
  version: 172,
  name: "hideout-channels",
  source: "human-only private Discord consultations",
  up(db) {
    db.exec(`CREATE TABLE hideouts (
      id TEXT PRIMARY KEY,
      guild_id TEXT NOT NULL,
      requester_id TEXT NOT NULL,
      channel_id TEXT UNIQUE,
      status TEXT NOT NULL CHECK (status IN ('provisioning', 'open', 'closed')),
      viewers_json TEXT NOT NULL,
      initial_message_id TEXT,
      pending_json TEXT
    );
    CREATE INDEX hideouts_by_guild_status ON hideouts(guild_id, status);`);
  },
};
