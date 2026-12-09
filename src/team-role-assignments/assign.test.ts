import { describe, expect, it, vi } from "vitest";
import { createAssignTeamRole, type TeamRoleAssignmentInput, type TeamRoleGuild } from "./assign.js";

const role = { id: "role", name: "Clicker", managed: false, permissions: 0n, mentionable: false, hoist: false };
const request: TeamRoleAssignmentInput = {
  teamId: "team", actor: { source: "http", id: "local-admin" },
  request: { role_name: "Clicker", action: "add", discord_user_ids: ["a", "b", "c", "d"] },
};

function fixture() {
  const members = new Map([["a", false], ["b", true], ["d", false]]);
  const guild = {
    id: "company-guild",
    listRoles: vi.fn<TeamRoleGuild["listRoles"]>(async () => ({ roles: [role] })),
    actorCanManage: vi.fn(async () => true),
    readMember: vi.fn<TeamRoleGuild["readMember"]>(async userId => {
      const state = members.get(userId);
      return state === undefined ? { error: "not_member" } : { hasRole: state };
    }),
    changeMember: vi.fn<TeamRoleGuild["changeMember"]>(async (userId, _roleId, _roleName, action) => {
      if (userId === "d") return "discord_denied";
      members.set(userId, action === "add");
      return null;
    }),
    publish: vi.fn(async () => undefined),
  };
  const guildFor = vi.fn(() => guild);
  const startAudit = vi.fn(async () => "audit");
  const recordResult = vi.fn(async () => {});
  const assign = createAssignTeamRole({
    guildFor, startAudit, recordResult,
    findTeam: () => ({ subsidiaryId: "company", roleNames: ["Clicker"] }),
  });
  return { assign, guild, guildFor, startAudit, recordResult };
}

describe("team role assignments", () => {
  it("uses the owning company's guild and records results even on a partial Discord rejection", async () => {
    const { assign, guild, guildFor, startAudit, recordResult } = fixture();
    const outcome = await assign(request);
    const results = [
      { discord_user_id: "a", status: "added" }, { discord_user_id: "b", status: "already_has" },
      { discord_user_id: "c", status: "not_member" }, { discord_user_id: "d", status: "failed", reason: "discord_denied" },
    ];
    expect(outcome).toEqual({ role_id: "role", dry_run: false, results });
    expect(guildFor).toHaveBeenCalledWith("company");
    expect(startAudit).toHaveBeenCalledWith(expect.objectContaining({ actor: "http:local-admin", roleId: "role", userIds: ["a", "b", "c", "d"] }));
    expect(recordResult.mock.calls).toEqual(results.map(result => ["audit", result]));
    expect(startAudit.mock.invocationCallOrder[0]).toBeLessThan(guild.changeMember.mock.invocationCallOrder[0]);
    expect(guild.publish).toHaveBeenCalledWith("audit", expect.objectContaining({ teamId: "team" }), results);
  });

  it("projects a removal without changing Discord or posting a card", async () => {
    const { assign, guild } = fixture();
    expect(await assign({ ...request, request: { ...request.request, action: "remove", dry_run: true } })).toMatchObject({
      dry_run: true, results: [
        { discord_user_id: "a", status: "not_has" }, { discord_user_id: "b", status: "removed" },
        { discord_user_id: "c", status: "not_member" }, { discord_user_id: "d", status: "not_has" },
      ],
    });
    expect(guild.changeMember).not.toHaveBeenCalled();
    expect(guild.publish).not.toHaveBeenCalled();
    await assign({ ...request, request: { ...request.request, action: "remove" } });
    expect(guild.changeMember).toHaveBeenCalledExactlyOnceWith("b", "role", "Clicker", "remove", "audit");
  });

  it("serializes repeated adds and skips the already assigned role", async () => {
    const { assign, guild } = fixture();
    const same = { ...request, request: { ...request.request, discord_user_ids: ["a", "a"] } };
    const [, repeated] = await Promise.all([assign(same), assign(same)]);
    expect(repeated).toMatchObject({ results: [{ discord_user_id: "a", status: "already_has" }] });
    expect(guild.changeMember).toHaveBeenCalledTimes(1);
  });

  it("rejects unconfigured, unsafe and cross-guild requests before mutation", async () => {
    const { assign, guild } = fixture();
    expect(await assign({ ...request, request: { ...request.request, role_name: "Other" } }))
      .toEqual({ error: "role_not_configured" });
    expect(guild.listRoles).not.toHaveBeenCalled();
    guild.listRoles.mockResolvedValueOnce({ roles: [{ ...role, managed: true }] });
    expect(await assign(request)).toEqual({ error: "unsafe_role" });
    expect(await assign({ ...request, actor: { source: "discord", id: "actor", guildId: "another-guild" } }))
      .toEqual({ error: "team_not_found" });
    guild.actorCanManage.mockResolvedValueOnce(false);
    expect(await assign({ ...request, actor: { source: "discord", id: "actor", guildId: guild.id } }))
      .toEqual({ error: "actor_cannot_manage_role" });
    expect(guild.changeMember).not.toHaveBeenCalled();
  });
});
