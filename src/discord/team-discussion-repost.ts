import type { Database } from "better-sqlite3";
import { Routes, type Client } from "discord.js";
import { TeamsRepo } from "../db/teams-repo.js";
import { DiscussionDailyRepository } from "../team-discussion-conversation/daily-repository.js";
import type { DiscussionDeliver } from "../team-discussion-conversation/conversation.js";
import { discordDiscussionDelivery } from "./team-discussion-delivery.js";
import { discussionOwner } from "./team-discussion.js";

export function discordDiscussionRepostDelivery(input: { db: Database; client: Client; teamId: string }) {
  const { db, client, teamId } = input;
  const teams = new TeamsRepo(db);
  const adapters = new Map<string, DiscussionDeliver>();
  let botUserId: string | undefined;

  return async (guildId: string): Promise<DiscussionDeliver> => {
    const existing = adapters.get(guildId);
    if (existing) return existing;

    if (!botUserId) {
      const user = await client.rest.get(Routes.user()) as { id: string; bot?: boolean };
      if (user.bot !== true || !/^\d+$/.test(user.id)) throw new Error("Discord Bot を確認できません");
      botUserId = user.id;
    }
    const guild = await client.guilds.fetch(guildId);
    // A REST-only client has no gateway cache for permissionsFor().
    await Promise.all([guild.roles.fetch(), guild.members.fetch({ user: botUserId })]);
    const deliver = discordDiscussionDelivery({
      guild,
      daily: new DiscussionDailyRepository(db, guildId),
      repostBotUserId: botUserId,
      ownsTeam: id => id === teamId,
      ownerOf: (channel, category) => discussionOwner(db, channel, category),
      noticeChannelId: id => teams.surfaceChannelId(id, "AI通知"),
      noticeOwnerOf: (channel, category) => {
        const team = teams.findBySurfaceChannelId(channel);
        return category && team?.discord_category_id === category ? team.id : null;
      },
    });
    adapters.set(guildId, deliver);
    return deliver;
  };
}
