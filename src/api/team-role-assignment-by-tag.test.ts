import { describe, expect, it, vi } from "vitest";
import { makeTestApp } from "../../tests/helpers/test-app.js";
import { createAssignTeamRole, type TeamRoleGuild } from "../team-role-assignments/assign.js";
import { createAssignTeamRoleByTag, type ListTeamRoleMembers } from "../team-role-assignments/assign-by-tag.js";
import type { WebSsoGate } from "../web-sso/http-gate.js";

const matchedId = "123456789012345678";
const hasRoleId = "223456789012345678";
const ambiguousId = "323456789012345678";
const failedId = "423456789012345678";
const privateName = "非公開の氏名 ClickerA";
const members = [
  { id: matchedId, username: "user1", nickname: privateName },
  { id: hasRoleId, username: "user2", globalName: "another ClickerA" },
  { id: ambiguousId, username: "ClickerA ClickerB" },
  { id: failedId, username: "ClickerA third" },
];
const request = { role_name: "Alpha", action: "add", dry_run: true, reason: "運用確認" };
const webSso: WebSsoGate = {
  decide: async header => header("authorization") === "authorized-admin"
    ? { kind: "allow", session: { userId: "admin", projectKey: "cc", organizationId: "hq", organizationRole: "admin", expiresAt: 1 } }
    : { kind: "deny", status: 401, reason: "login required" },
  close: () => undefined,
};

async function fixture() {
  const team = {
    subsidiaryId: "company", roleNames: ["Alpha", "Beta"],
    memberTags: { Alpha: ["ClickerA"], Beta: ["ClickerB"] },
  };
  const listMembers = vi.fn<ListTeamRoleMembers>(async () => ({ guildId: "guild", members }));
  const guild = {
    id: "guild",
    listRoles: vi.fn(async () => ({ roles: [{
      id: "role", name: "Alpha", managed: false, permissions: 0n, mentionable: false, hoist: false,
    }] })),
    actorCanManage: vi.fn(async () => true),
    readMember: vi.fn<TeamRoleGuild["readMember"]>(async id =>
      id === failedId ? { error: "not_member" } : { hasRole: id === hasRoleId }),
    changeMember: vi.fn<TeamRoleGuild["changeMember"]>(async () => null),
    publish: vi.fn<TeamRoleGuild["publish"]>(async () => {}),
  } satisfies TeamRoleGuild;
  const startAudit = vi.fn(async () => "audit-1");
  const recordResult = vi.fn(async () => {});
  const findTeam = vi.fn(() => team);
  const assign = createAssignTeamRole({ findTeam, guildFor: () => guild, startAudit, recordResult });
  const assignByTag = createAssignTeamRoleByTag({ findTeam, listMembers, assign });
  const { app, teams } = await makeTestApp({ webSso, assignTeamRoleByTag: assignByTag });
  const row = await teams.create({ name: "Clickers", slug: "clickers" });
  const submit = (body: object = request, authorization = "authorized-admin") =>
    app.request(`/v1/teams/${row.id}/role-assignments/by-tag`, {
      method: "POST", body: JSON.stringify(body), headers: { authorization, "content-type": "application/json" },
    });
  return { submit, listMembers, guild, startAudit, recordResult, team };
}

describe("team role assignment by member tag HTTP", () => {
  it("previews IDs and outcomes only, with no mutation, audit card, or name leakage", async () => {
    const { submit, listMembers, guild, startAudit, recordResult } = await fixture();
    const stderr = vi.spyOn(console, "error");
    const warn = vi.spyOn(console, "warn");
    try {
      const response = await submit();
      expect(response.status).toBe(200);
      expect(await response.json()).toEqual({
        dry_run: true,
        counts: { matched: 3, added: 1, already_has: 1, ambiguous: 1, failed: 1 },
        results: [
          { discord_user_id: matchedId, status: "added" },
          { discord_user_id: hasRoleId, status: "already_has" },
          { discord_user_id: failedId, status: "failed" },
          { discord_user_id: ambiguousId, status: "ambiguous" },
        ],
      });
      expect(listMembers).toHaveBeenCalledExactlyOnceWith("company");
      expect(guild.changeMember).not.toHaveBeenCalled();
      expect(guild.publish).not.toHaveBeenCalled();
      expect(startAudit).toHaveBeenCalledOnce();
      expect(recordResult).toHaveBeenCalledTimes(3);
      const captured = JSON.stringify([startAudit.mock.calls, recordResult.mock.calls, stderr.mock.calls, warn.mock.calls]);
      for (const name of [privateName, "another ClickerA", "ClickerA ClickerB", "ClickerA third", "user1", "user2"]) {
        expect(captured).not.toContain(name);
      }
    } finally {
      stderr.mockRestore();
      warn.mockRestore();
    }
  });

  it("adds only eligible members without the role", async () => {
    const { submit, guild } = await fixture();
    const response = await submit({ ...request, dry_run: false });
    expect(response.status).toBe(200);
    expect(guild.changeMember).toHaveBeenCalledExactlyOnceWith(matchedId, "role", "Alpha", "add", "audit-1");
  });

  it("stops before assignment when Discord members are unavailable", async () => {
    const { submit, listMembers, guild, startAudit } = await fixture();
    listMembers.mockResolvedValue({ error: "members_unavailable", reason: "permission_or_intent" });
    const response = await submit();
    expect(response.status).toBe(503);
    expect(await response.json()).toEqual({ error: "members_unavailable", reason: "permission_or_intent" });
    expect(startAudit).not.toHaveBeenCalled();
    expect(guild.changeMember).not.toHaveBeenCalled();
  });

  it("rejects unauthorized callers, unregistered roles, and remove before requesting members", async () => {
    const { submit, listMembers } = await fixture();
    expect((await submit(request, "unauthorized")).status).toBe(401);
    expect((await submit({ ...request, action: "remove" })).status).toBe(400);
    const response = await submit({ ...request, role_name: "Unknown" });
    expect(response.status).toBe(409);
    expect(await response.json()).toEqual({ error: "role_not_configured" });
    expect(listMembers).not.toHaveBeenCalled();
  });

  it("invalidates a selection when team tags change while Discord is queried", async () => {
    const { submit, listMembers, guild, team } = await fixture();
    listMembers.mockImplementationOnce(async () => {
      team.memberTags.Alpha = ["new marker"];
      return { guildId: "guild", members };
    });
    const response = await submit({ ...request, dry_run: false });
    expect(response.status).toBe(409);
    expect(await response.json()).toEqual({ error: "role_changed" });
    expect(guild.changeMember).not.toHaveBeenCalled();
  });
});
