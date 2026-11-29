import { escapeMarkdown, type APIEmbed } from "discord.js";

export default {
  post(value: APIEmbed, source: { id: string; guildId: string; name: string }, content: string, day?: string): boolean {
    const suffix = day ? `${day} (〜` : "の相談要約";
    return value.title?.startsWith(`#${escapeMarkdown(source.name)} ${suffix}`) === true
      && value.url === `https://discord.com/channels/${source.guildId}/${source.id}`
      && value.description === content && content.length > 0 && content.length <= 2000;
  },
};
