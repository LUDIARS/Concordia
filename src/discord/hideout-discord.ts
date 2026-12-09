import type { Awaitable } from "../shared/awaitable.js";
import type { Guild } from "discord.js";
import type { HideoutChannelPort } from "../consultation/hideout/service.js";
import { guildMemberIds } from "./guild-member-ids.js";
import { fetchHideoutChannel, provisionHideoutChannel, sendHideoutGuidance } from "./hideout-channel.js";
import { grantPrivateViewer, lockPrivateChannel, revokePrivateViewer, type PrivateCategoryStore } from "./private-channel-discord.js";

export interface HideoutDiscordOptions {
  categoryStore: PrivateCategoryStore;
  rosterIds(): Awaitable<readonly string[]>;
  log: { info(message: string): void; warn(message: string): void };
}

export function hideoutDiscord(guild: Guild, deps: HideoutDiscordOptions): HideoutChannelPort {
  return {
    approvers: async () => guildMemberIds(guild, (await deps.rosterIds()).filter(id => id !== guild.client.user?.id)),
    async provision(room, mayCreate) {
      const result = await provisionHideoutChannel(guild, deps.categoryStore, room, mayCreate);
      return result ? { id: result.channel.id, sendGuidance: () => sendHideoutGuidance(result.channel, room.id, result.created) } : null;
    },
    async apply(channelId, operation) {
      const channel = await fetchHideoutChannel(guild, channelId);
      if (!channel) return "channel_missing";
      if (operation.action === "close") {
        await lockPrivateChannel(channel, { includeThreads: true, log: deps.log });
      } else if (operation.action === "invite") {
        if ((await guildMemberIds(guild, [operation.userId])).length === 0) return "member_missing";
        await grantPrivateViewer(channel, operation.userId, "hideout invitation");
      } else if (channel.permissionOverwrites.cache.has(operation.userId)) {
        await revokePrivateViewer(channel, operation.userId, "hideout viewer removed");
      }
      return "applied";
    },
  };
}
