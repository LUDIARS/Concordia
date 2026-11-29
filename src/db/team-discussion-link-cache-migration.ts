import type { NumberedMigration } from "./migrator.js";

export const teamDiscussionLinkCacheMigration: NumberedMigration = {
  version: 167,
  name: "team-discussion-link-cache",
  source: "scoped evaluation link receipts keyed by message and URL hash v1",
  up(db) {
    db.exec(`
      CREATE TABLE team_discussion_link_cache (
        team_id TEXT NOT NULL,
        message_id TEXT NOT NULL,
        url_hash TEXT NOT NULL,
        status TEXT NOT NULL CHECK (status IN ('read', 'unverified')),
        value TEXT NOT NULL,
        PRIMARY KEY(team_id, message_id, url_hash),
        FOREIGN KEY(team_id, message_id) REFERENCES team_discussion_messages(team_id, message_id) ON DELETE CASCADE
      );
    `);
  },
};
