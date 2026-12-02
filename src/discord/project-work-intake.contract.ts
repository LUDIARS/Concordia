import { ChannelType } from "discord.js";
import type { WorkPost } from "../taskflow/project-work-actions.js";
import type { workPostFromMessage } from "./project-work-intake.js";

export default {
  post(result: WorkPost | undefined, message: Parameters<typeof workPostFromMessage>[0]): boolean {
    const human = Boolean(message.guildId) && !message.author.bot && !message.webhookId
      && !message.system && message.channel.type !== ChannelType.PrivateThread;
    if (!human) return result === undefined;
    return result?.guild === message.guildId && result.channel === message.channelId
      && result.id === message.id && result.text === message.content
      && result.revision === (message.editedTimestamp ?? message.createdTimestamp);
  },
};
