import { DiscordAPIError, Routes, type Guild, type RESTGetAPIGuildMembersResult } from "discord.js";
import type { TeamRoleMemberList } from "../team-role-assignments/assign-by-tag.js";

const PAGE_SIZE = 1000;

export async function listTeamRoleMembers(lookup: () => Guild | null): Promise<TeamRoleMemberList> {
  const guild = lookup();
  if (!guild) return { error: "members_unavailable", reason: "guild_unavailable" };

  // Use raw REST so listing does not hydrate Discord.js's member and user caches.
  const members: Extract<TeamRoleMemberList, { members: unknown }>["members"][number][] = [];
  let cursor = 0n;
  try {
    while (lookup() === guild) {
      const query = new URLSearchParams({ limit: String(PAGE_SIZE) });
      if (cursor > 0n) query.set("after", String(cursor));
      const page = await guild.client.rest.get(Routes.guildMembers(guild.id), { query }) as RESTGetAPIGuildMembersResult;
      if (lookup() !== guild) break;
      let highest = cursor;
      for (const { nick, user } of page) {
        const id = BigInt(user.id);
        if (id > highest) highest = id;
        members.push({ id: user.id, nickname: nick, globalName: user.global_name, username: user.username });
      }
      if (page.length < PAGE_SIZE) return { guildId: guild.id, members };
      if (highest <= cursor) return { error: "members_unavailable", reason: "discord_request_failed" };
      cursor = highest;
    }
    return { error: "members_unavailable", reason: "guild_unavailable" };
  } catch (error) {
    // SDK errors can carry upstream payloads. Return only a fixed reason code.
    const reason = error instanceof DiscordAPIError && (error.status === 401 || error.status === 403)
      ? "permission_or_intent" : "discord_request_failed";
    return { error: "members_unavailable", reason };
  }
}
