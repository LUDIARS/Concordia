import { DiscordAPIError, type Guild } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import { listTeamRoleMembers } from "./team-role-member-list.js";

const apiMember = (index: number) => ({
  nick: "Guild Nickname",
  user: { id: String(100000000000000000n + BigInt(index)), global_name: "Global Name", username: "username" },
});

describe("team role REST member listing", () => {
  it("reads up to 1000 members at a time using the highest snowflake as cursor", async () => {
    const firstPage = Array.from({ length: 1000 }, (_, index) => apiMember(index)).reverse();
    const get = vi.fn().mockResolvedValueOnce(firstPage).mockResolvedValueOnce([apiMember(1000)]);
    const guild = { id: "guild", client: { rest: { get } } } as unknown as Guild;
    const result = await listTeamRoleMembers(() => guild);
    expect(get.mock.calls.map(([route, options]) => [route, options.query.toString()])).toEqual([
      ["/guilds/guild/members", "limit=1000"],
      ["/guilds/guild/members", "limit=1000&after=100000000000000999"],
    ]);
    expect(result).toMatchObject({ guildId: "guild", members: expect.arrayContaining([{
      id: apiMember(1000).user.id, nickname: "Guild Nickname", globalName: "Global Name", username: "username",
    }]) });
    if ("members" in result) expect(result.members).toHaveLength(1001);
  });

  it("discards a partial list when a later request is denied", async () => {
    const denied = new DiscordAPIError(
      { message: "private nickname in upstream error", code: 50001 }, 50001, 403, "GET", "/members", {},
    );
    const get = vi.fn().mockResolvedValueOnce(Array.from({ length: 1000 }, (_, index) => apiMember(index)))
      .mockRejectedValueOnce(denied);
    const guild = { id: "guild", client: { rest: { get } } } as unknown as Guild;
    expect(await listTeamRoleMembers(() => guild)).toEqual({ error: "members_unavailable", reason: "permission_or_intent" });
  });

  it("discards the result when the guild binding changes during a request", async () => {
    let active: Guild | null;
    const get = vi.fn(async () => {
      active = null;
      return [apiMember(0)];
    });
    active = { id: "guild", client: { rest: { get } } } as unknown as Guild;
    expect(await listTeamRoleMembers(() => active)).toEqual({ error: "members_unavailable", reason: "guild_unavailable" });
  });
});
