import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { createTeamRoleAssignmentAudit } from "./team-role-assignment-audit.js";

describe("team role assignment audit", () => {
  it("records IDs and each outcome before publishing any summary", async () => {
    const db = makeTestDb();
    const audit = createTeamRoleAssignmentAudit(testDbPort(db));
    const id = await audit.startAudit({ teamId: "team", guildId: "guild", actor: "discord:operator-id",
      roleId: "role", action: "add", dryRun: false, userIds: ["user-a", "user-b"], error: null });
    const outcomes = () => db.prepare(`SELECT discord_user_id, status, reason FROM team_role_assignment_outcomes
      WHERE audit_id = ? ORDER BY discord_user_id`).all(id);
    expect(outcomes()).toEqual([
      { discord_user_id: "user-a", status: "pending", reason: null },
      { discord_user_id: "user-b", status: "pending", reason: null },
    ]);
    await audit.recordResult(id, { discord_user_id: "user-a", status: "added" });
    await audit.recordResult(id, { discord_user_id: "user-b", status: "failed", reason: "discord_denied" });
    expect(outcomes()).toEqual([
      { discord_user_id: "user-a", status: "added", reason: null },
      { discord_user_id: "user-b", status: "failed", reason: "discord_denied" },
    ]);
    expect(db.prepare(`SELECT id, team_id, guild_id, actor, role_id, action, dry_run, error
      FROM team_role_assignment_audits`).all()).toEqual([
      { id, team_id: "team", guild_id: "guild", actor: "discord:operator-id", role_id: "role", action: "add", dry_run: 0, error: null },
    ]);
  });
});
