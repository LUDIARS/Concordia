import { randomUUID } from "node:crypto";
import type Database from "better-sqlite3";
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

export function createTeamRoleAssignmentAudit(db: Database.Database) {
  const startAudit = db.transaction((input: AssignmentAudit): string => {
    const id = randomUUID();
    db.prepare(`INSERT INTO team_role_assignment_audits
      (id, team_id, guild_id, actor, role_id, action, dry_run, error, created_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)`)
      .run(id, input.teamId, input.guildId, input.actor, input.roleId, input.action, Number(input.dryRun), input.error, Date.now());
    const insert = db.prepare(`INSERT INTO team_role_assignment_outcomes
      (audit_id, discord_user_id, status, reason) VALUES (?, ?, ?, ?)`);
    for (const userId of input.userIds) {
      insert.run(id, userId, input.error ? "rejected" : "pending", input.error);
    }
    return id;
  });

  return {
    startAudit,
    recordResult(auditId: string, result: MemberResult): void {
      db.prepare(`UPDATE team_role_assignment_outcomes SET status = ?, reason = ?
        WHERE audit_id = ? AND discord_user_id = ?`)
        .run(result.status, result.status === "failed" ? result.reason : null, auditId, result.discord_user_id);
    },
  };
}
