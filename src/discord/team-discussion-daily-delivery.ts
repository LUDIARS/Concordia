import { createHash } from "node:crypto";
import { PermissionFlagsBits, type APIEmbed, type TextChannel } from "discord.js";
import type { DiscussionDailyRepository } from "../team-discussion-conversation/daily-repository.js";
import { definiteDiscordRejection } from "./sprint-dialogues-surface.js";

const HISTORY_CLOCK_MARGIN_MS = 10_000;

function canReplace(error: unknown): boolean {
  const code = (error as { code?: unknown } | null)?.code;
  return code === 10008 || code === 50005 || code === 50013;
}

async function findUnacknowledged(notice: TextChannel, botUserId: string, marker: string, startedAt: number,
  signal: AbortSignal): Promise<string | null> {
  // Discord returns an empty page without this permission, even if our post exists.
  if (!notice.permissionsFor(botUserId)?.has(PermissionFlagsBits.ReadMessageHistory)) {
    throw new Error("The team AI notice history cannot be verified");
  }
  let before: string | undefined;
  const oldestPossible = startedAt - HISTORY_CLOCK_MARGIN_MS;
  while (!signal.aborted) {
    const page = await notice.messages.fetch({ limit: 100, before, cache: false });
    const match = page.find(message => message.author.id === botUserId
      && message.embeds.some(embed => embed.footer?.text === marker));
    if (match) return match.id;
    const oldest = page.last();
    if (!oldest || oldest.createdTimestamp < oldestPossible || page.size < 100) return null;
    before = oldest.id;
  }
  return null;
}

export async function deliverDailyDiscussionPart(input: {
  repo: DiscussionDailyRepository;
  key: Parameters<DiscussionDailyRepository["part"]>[0];
  notice: TextChannel;
  embed: APIEmbed;
  isAllowed: () => boolean;
  signal: AbortSignal;
  now: () => number;
  botUserId?: string;
}): Promise<string | null> {
  const { repo, key, notice, embed, signal } = input;
  if (signal.aborted || !input.isAllowed()) return null;
  const previous = repo.part(key);
  if (previous?.messageId) {
    try {
      const edited = await notice.messages.edit(previous.messageId, { embeds: [{
        ...embed, footer: { text: markerFor(key, previous.generation) },
      }], allowedMentions: { parse: [] } });
      return edited.id;
    } catch (error) {
      if (!canReplace(error)) throw error;
    }
  }
  if (signal.aborted || !input.isAllowed()) return null;
  const pending = previous && !previous.messageId ? previous : repo.begin(key, previous, input.now());
  const marker = markerFor(key, pending.generation);
  const recovered = pending === previous
    ? await findUnacknowledged(notice, input.botUserId ?? notice.client.user.id, marker, pending.startedAt, signal)
    : null;
  if (signal.aborted || !input.isAllowed()) return null;
  const options = { embeds: [{ ...embed, footer: { text: marker } }], allowedMentions: { parse: [] as [] } };
  let messageId: string;
  try {
    messageId = recovered
      ? (await notice.messages.edit(recovered, options)).id
      : (await notice.send({ ...options, nonce: marker, enforceNonce: true })).id;
  } catch (error) {
    // Only a definitive initial send rejection can fail the range without reconciliation.
    if (!previous && definiteDiscordRejection(error) && (error as { status: number }).status !== 429) throw error;
    throw new Error("Daily discussion delivery could not be confirmed", { cause: error });
  }
  repo.receive(key, pending.generation, messageId);
  return messageId;
}

function markerFor(key: Parameters<DiscussionDailyRepository["part"]>[0], generation: number): string {
  return createHash("sha256").update(JSON.stringify([
    "daily-discussion", key.teamId, key.channelId, key.day, key.part, key.noticeId, generation,
  ])).digest("hex").slice(0, 24);
}
