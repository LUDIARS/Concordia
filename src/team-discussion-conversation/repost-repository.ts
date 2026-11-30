import type { Database } from "better-sqlite3";
import type { DiscussionScope } from "./repository.js";

export type DeliveredDiscussion = DiscussionScope & { guildId: string; through: string; delta: string };

export function deliveredDiscussionSummaries(db: Database, teamId: string): DeliveredDiscussion[] {
  return db.prepare(`
    SELECT guild_id AS guildId, team_id AS teamId, channel_id AS channelId, surface_id AS surfaceId,
      attempt_through AS through, delta
    FROM team_discussion_facilitation
    WHERE team_id = ? AND state = 'done' AND delivered_through = attempt_through AND length(delta) > 0
      AND CASE WHEN json_valid(receipt_ids) THEN json_array_length(receipt_ids) > 0 ELSE 0 END
    ORDER BY guild_id, channel_id
  `).all(teamId) as DeliveredDiscussion[];
}
