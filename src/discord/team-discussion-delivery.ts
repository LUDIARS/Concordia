// @spec チーム相談のファシリテーション
import type { Awaitable } from "../shared/awaitable.js";
import { createHash } from "node:crypto";
import { ChannelType, type Guild, type MessageCreateOptions } from "discord.js";
import { DiscussionDeliveryRejected, DiscussionDeliveryRetryable, type DiscussionDeliver } from "../team-discussion-conversation/conversation.js";
import type { DiscussionDailyRepository } from "../team-discussion-conversation/daily-repository.js";
import { canDeliverDiscussionNotice } from "../team-discussion-conversation/notice-policy.js";
import { chunkForDiscord } from "./formatter.js";
import { definiteDiscordRejection } from "./sprint-dialogues-surface.js";
import { discussionNoticeEmbed } from "./team-discussion-notice.js";
import { deliverDailyDiscussionPart } from "./team-discussion-daily-delivery.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:b634f759 */
import augurContract_8daa9c80 from './team-discussion-delivery.contract.js'; /* augur-inject:contract-predicate:262b9876 */

export function discussionPostOptions(channelId: string, through: string, part: number, content: string): MessageCreateOptions {
  return {
    content,
    allowedMentions: { parse: [] },
    nonce: createHash("sha256").update(`team-discussion:${channelId}:${through}:${part}`).digest("hex").slice(0, 24),
    enforceNonce: true,
  };
}
// @ts-expect-error augur-inject
discussionPostOptions = contract(discussionPostOptions, { ...augurContract_8daa9c80, contractId: 'team-discussion-facilitator-C-205', mode: 'observe', sample: 1, where: 'src/discord/team-discussion-delivery.ts:8', rule: 'contract-wrap', id: '8daa9c80' }); /* augur-inject:contract-wrap:8daa9c80 */

export function discordDiscussionDelivery(input: {
  guild: Guild;
  ownerOf: (channel: string, category: string | null) => Awaitable<string | null>;
  noticeChannelId: (teamId: string) => Awaitable<string | null>;
  noticeOwnerOf: (channel: string, category: string | null) => Awaitable<string | null>;
  ownsTeam: (teamId: string) => boolean;
  daily: DiscussionDailyRepository;
  now?: () => number;
}): DiscussionDeliver {
  return async (job, signal) => {
    if (signal.aborted) return null;
    let channel;
    try {
      channel = await input.guild.channels.fetch(job.channelId);
    } catch (error) {
      throw new DiscussionDeliveryRejected("The discussion channel could not be verified", { cause: error });
    }
    if (signal.aborted) return null;
    if (!channel?.isSendable() || channel.type === ChannelType.PrivateThread) {
      throw new DiscussionDeliveryRejected("Discussion channel is unavailable");
    }
    const surface = channel.isThread() ? channel.parent : channel;
    if (surface?.id !== job.surfaceId || await input.ownerOf(surface.id, surface.parentId) !== job.teamId || !input.ownsTeam(job.teamId)) {
      throw new DiscussionDeliveryRejected("Discussion scope no longer matches");
    }

    const noticeId = await input.noticeChannelId(job.teamId);
    if (!noticeId || noticeId === channel.id || noticeId === surface.id) {
      throw new DiscussionDeliveryRejected("The team AI notice surface is unavailable");
    }
    let notice;
    try {
      notice = await input.guild.channels.fetch(noticeId, { force: true });
    } catch (error) {
      throw new DiscussionDeliveryRejected("The team AI notice channel could not be verified", { cause: error });
    }
    if (signal.aborted) return null;
    if (notice?.type !== ChannelType.GuildText || !notice.isSendable()) {
      throw new DiscussionDeliveryRejected("The team AI notice channel is unavailable");
    }
    const isAllowed = async (): Promise<boolean> => await input.noticeChannelId(job.teamId) === notice.id && canDeliverDiscussionNotice(
      job.teamId, await input.ownerOf(surface.id, surface.parentId), await input.noticeOwnerOf(notice.id, notice.parentId),
      input.ownsTeam(job.teamId),
    );
    if (!(await isAllowed())) {
      throw new DiscussionDeliveryRejected("The team AI notice scope no longer matches");
    }

    const range = job.day ? { ...job, day: job.day } : null;
    const chunks = chunkForDiscord(range ? await input.daily.accumulate(range, job.delta) : job.delta, 2000);
    const content = chunks[job.part];
    if (!content) throw new DiscussionDeliveryRejected("The saved summary part is missing");
    if (range) {
      const key = { ...range, noticeId: notice.id };
      try {
        const id = await deliverDailyDiscussionPart({ repo: input.daily, key, notice, signal, isAllowed,
          embed: discussionNoticeEmbed(channel, content, range.day), now: input.now ?? Date.now });
        return id ? { id, last: job.part === chunks.length - 1 } : null;
      } catch (error) {
        if (definiteDiscordRejection(error) && job.part === 0 && (error as { status: number }).status !== 429) {
          await input.daily.discard(range);
          throw new DiscussionDeliveryRejected("Discord rejected the daily discussion summary", { cause: error });
        }
        throw new DiscussionDeliveryRetryable("Daily discussion delivery will be reconciled", { cause: error });
      }
    }

    try {
      // Complete a pre-migration range with its original part boundaries and nonce.
      const sent = await notice.send({
        ...discussionPostOptions(job.channelId, job.through, job.part, content),
        content: undefined,
        embeds: [discussionNoticeEmbed(channel, content)],
      });
      return { id: sent.id, last: job.part === chunks.length - 1 };
    } catch (error) {
      if (definiteDiscordRejection(error)) throw new DiscussionDeliveryRejected("Discord rejected the discussion summary", { cause: error });
      throw error;
    }
  };
}
