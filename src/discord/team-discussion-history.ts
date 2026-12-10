import type { DbQueryable } from "../db/port/types.js";
import { ChannelType, type Guild, type Message, type TextChannel, type ThreadChannel } from "discord.js";
import { isRecentDiscussionPost } from "../team-discussion-conversation/answer-recovery-policy.js";
import { DISCUSSIONS, collectTeamMessage, discussionOwner } from "./team-discussion.js";

/** Recover public discussion history when the team bot reconnects. Never list other guild channels. */
export async function readTeamDiscussionHistory(
  db: DbQueryable, guild: Guild, team: string, stopped: () => boolean, startedAt?: number,
  excludesChannel?: (channelId: string) => boolean,
): Promise<Message[]> {
  const recent: Message[] = [];
  const owns = (id: string) => id === team;
  async function read(channel: TextChannel | ThreadChannel) {
    if (stopped() || channel.type === ChannelType.PrivateThread) return;
    const surface = channel.isThread() ? channel.parent : channel;
    if (!surface || excludesChannel?.(surface.id) || await discussionOwner(db, surface.id, surface.parentId) !== team) return;
    let before: string | undefined;
    while (!stopped()) {
      const messages = await channel.messages.fetch({ limit: 100, before, cache: false });
      if (stopped()) return;
      for (const message of messages.values()) {
        const stored = await collectTeamMessage(db, owns, message);
        // Live arrivals during a long scan can be newer than its starting time.
        if (stored && startedAt !== undefined
            && isRecentDiscussionPost(message.createdTimestamp, Math.max(startedAt, message.createdTimestamp))) {
          recent.push(message);
        }
      }
      if (messages.size < 100) return;
      const oldest = [...messages.keys()].reduce((a, b) => BigInt(a) < BigInt(b) ? a : b);
      if (before === oldest) return;
      before = oldest;
    }
  }
  const rows = await db.query<{ surface: string; channel_id: string }>("SELECT surface, channel_id FROM team_surfaces WHERE team_id=?", [team]);
  for (const row of rows) {
    if (stopped()) return [];
    if (!DISCUSSIONS.some(s => s === row.surface) || excludesChannel?.(row.channel_id)) continue;
    const surface = await guild.channels.fetch(row.channel_id);
    if (stopped()) return [];
    if (!surface || await discussionOwner(db, surface.id, surface.parentId) !== team) continue;
    if (surface.type !== ChannelType.GuildForum && surface.type !== ChannelType.GuildText) continue;
    if (surface.type === ChannelType.GuildText) await read(surface);
    const active = await surface.threads.fetchActive();
    for (const thread of active.threads.values()) if (thread.parentId === surface.id) await read(thread);
    let before: Date | undefined;
    while (!stopped()) {
      const archived = await surface.threads.fetchArchived({ type: "public", before, limit: 100 }, false);
      for (const thread of archived.threads.values()) if (thread.parentId === surface.id) await read(thread);
      const last = archived.threads.last()?.archivedAt;
      if (!archived.hasMore || !last || (before && last >= before)) break;
      before = last;
    }
  }
  return stopped() ? [] : recent;
}
