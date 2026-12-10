import type { GoalDeliveryKey, GoalDeliveryStore } from "../team-goal-announcements/announce.js";
import type { GoalReceipt } from "../team-goal-announcements/policy.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";

export function createGoalDeliveryStore(db: DbQueryable): GoalDeliveryStore {
  return {
    reserve({ guildId, teamId, requestKey }: GoalDeliveryKey, fingerprint: string) {
      return inWriteTransaction(db, async (tx) => {
        const inserted = await tx.exec(`
          INSERT INTO team_goal_announcements (guild_id, team_id, request_key, fingerprint)
          VALUES (?, ?, ?, ?) ON CONFLICT (guild_id, team_id, request_key) DO NOTHING
        `, [guildId, teamId, requestKey, fingerprint]);
        if (inserted.changes === 1) return null;
        const existing = await queryOne<GoalReceipt>(tx, `
          SELECT fingerprint, message_id AS messageId FROM team_goal_announcements
          WHERE guild_id = ? AND team_id = ? AND request_key = ?
        `, [guildId, teamId, requestKey]);
        if (!existing) throw new Error("Team goal reservation missing");
        return existing;
      });
    },
    async confirm({ guildId, teamId, requestKey }, messageId) {
      const result = await db.exec(`
        UPDATE team_goal_announcements SET message_id = ?
        WHERE guild_id = ? AND team_id = ? AND request_key = ? AND message_id IS NULL
      `, [messageId, guildId, teamId, requestKey]);
      if (result.changes !== 1) throw new Error("Team goal receipt could not be saved");
    },
  };
}
