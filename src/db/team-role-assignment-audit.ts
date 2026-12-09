import { randomUUID } from "node:crypto";
import { inWriteTransaction } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";
import type { AssignmentAudit, MemberResult } from "../team-role-assignments/assign.js";
import type { NumberedMigration } from "./migrator.js";

export const teamRoleAssignmentAuditMigration: NumberedMigration = {
  version: 166,
  name: "team-role-assignment-audit",
  source: "CC-TEAM-ROLE-02 audit request and per-user outcomes v1",
  up(db) {
    db.exec(`
      CREATE TABLE IF NOT EXISTS team_role_assignment_audits (
        id TEXT PRIMARY KEY, team_id TEXT NOT NULL, guild_id TEXT NOT NULL, actor TEXT NOT NULL,
        role_id TEXT, action TEXT NOT NULL, dry_run INTEGER NOT NULL, error TEXT, created_at INTEGER NOT NULL
      );
      CREATE TABLE IF NOT EXISTS team_role_assignment_outcomes (
        audit_id TEXT NOT NULL REFERENCES team_role_assignment_audits(id), discord_user_id TEXT NOT NULL,
        status TEXT NOT NULL, reason TEXT, PRIMARY KEY(audit_id, discord_user_id)
      );
    `);
  },
};

export function createTeamRoleAssignmentAudit(db: DbQueryable) {
  return {
    /** 依頼と人ごとの結果の行を 1 つのトランザクションで書く。 */
    startAudit(input: AssignmentAudit): Promise<string> {
      return inWriteTransaction(db, async (tx) => {
        const id = randomUUID();
        await tx.exec(`INSERT INTO team_role_assignment_audits
      (id, team_id, guild_id, actor, role_id, action, dry_run, error, created_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)`,
          [id, input.teamId, input.guildId, input.actor, input.roleId, input.action, Number(input.dryRun), input.error, Date.now()]);
        for (const userId of input.userIds) {
          await tx.exec(`INSERT INTO team_role_assignment_outcomes
      (audit_id, discord_user_id, status, reason) VALUES (?, ?, ?, ?)`, [id, userId, input.error ? "rejected" : "pending", input.error]);
        }
        return id;
      });
    },
    async recordResult(auditId: string, result: MemberResult): Promise<void> {
      await db.exec(`UPDATE team_role_assignment_outcomes SET status = ?, reason = ?
        WHERE audit_id = ? AND discord_user_id = ?`,
        [result.status, result.status === "failed" ? result.reason : null, auditId, result.discord_user_id]);
    },
  };
}
