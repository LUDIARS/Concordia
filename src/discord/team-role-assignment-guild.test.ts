import { Collection, DiscordAPIError, RESTJSONErrorCodes, type Guild } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import type { TeamsRepo } from "../db/teams-repo.js";
import { teamRoleGuild } from "./team-role-assignment-guild.js";

function fixture() {
  const role = { id: "role", name: "Clicker", managed: false, permissions: { bitfield: 0n }, mentionable: false, hoist: false, editable: true };
  const roles = new Collection([[role.id, role]]);
  const members = { fetch: vi.fn(), addRole: vi.fn(), removeRole: vi.fn() };
  const guild = { id: "guild", roles: { fetch: async () => roles, cache: roles }, members };
  const lookup = vi.fn<() => Guild | null>(() => guild as unknown as Guild);
  const adapter = teamRoleGuild(lookup, {} as TeamsRepo, { info: vi.fn(), warn: vi.fn() });
  if (!adapter) throw new Error("expected active guild");
  return { adapter, lookup, members, role };
}

function discordError(code: RESTJSONErrorCodes, status: number): DiscordAPIError {
  return new DiscordAPIError({ message: "private Discord error", code }, code, status, "GET", "url", {});
}

describe("team role Discord adapter", () => {
  it("fetches exact member state and only classifies Discord's Unknown Member as not_member", async () => {
    const { adapter, members } = fixture();
    members.fetch.mockRejectedValueOnce(discordError(RESTJSONErrorCodes.UnknownMember, 404));
    members.fetch.mockRejectedValueOnce(discordError(RESTJSONErrorCodes.MissingPermissions, 403));
    members.fetch.mockResolvedValueOnce({ roles: { cache: new Map([["role", true]]) } });
    expect(await adapter.readMember("user", "role")).toEqual({ error: "not_member" });
    expect(await adapter.readMember("user", "role")).toEqual({ error: "discord_denied" });
    expect(await adapter.readMember("user", "role")).toEqual({ hasRole: true });
    expect(members.fetch).toHaveBeenCalledWith({ user: "user", force: true });
  });

  it("uses a singular Discord update and refuses unsafe roles, hierarchy conflicts and retired runtimes", async () => {
    const { adapter, lookup, members, role } = fixture();
    expect(await adapter.changeMember("user", "role", "Clicker", "add", "audit")).toBeNull();
    expect(members.addRole).toHaveBeenCalledExactlyOnceWith({ user: "user", role: "role", reason: "Cc team role assignment audit" });
    role.editable = false;
    expect(await adapter.changeMember("user", "role", "Clicker", "remove", "audit")).toBe("bot_cannot_manage_role");
    role.mentionable = true;
    expect(await adapter.changeMember("user", "role", "Clicker", "remove", "audit")).toBe("role_changed");
    lookup.mockReturnValue(null);
    expect(await adapter.changeMember("user", "role", "Clicker", "remove", "audit")).toBe("discord_unavailable");
    expect(members.removeRole).not.toHaveBeenCalled();
  });
});
