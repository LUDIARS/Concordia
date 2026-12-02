import { ChannelType, type Guild, type TextChannel } from "discord.js";
import { hideoutChannelName } from "../consultation/hideout/channel-name.js";
import type { Hideout } from "../consultation/hideout/policy.js";
import {
  createPrivateChannel,
  ensurePrivateCategory,
  privateChannelOverwrites,
  type PrivateCategoryStore,
} from "./private-channel-discord.js";

export const HIDEOUT_CATEGORY = "個人相談";
export const HIDEOUT_CATEGORY_KEY = "hideout_category_id";
const HISTORY_PAGE_SIZE = 100;

const GUIDANCE = [
  "ここは個人相談の部屋です。相談者本人・このサーバーの講師とスタッフのうち権限を持つ人・Bot が閲覧できます。",
  "人同士で相談する部屋です。AI は投稿を読まず、返信や要約もしません。",
  "相談者本人と権限者は `/hideout invite` で人を招待し、`/hideout remove` で閲覧者から外せます。",
  "`/hideout close` で相談を終了できます。部屋と投稿は残り、閲覧できますが書き込みはできなくなります。",
].join("\n");

export async function fetchHideoutChannel(guild: Guild, channelId: string): Promise<TextChannel | null> {
  try {
    const channel = await guild.channels.fetch(channelId, { force: true });
    return channel?.type === ChannelType.GuildText ? channel : null;
  } catch (error) {
    if ((error as { code?: unknown }).code === 10003) return null; // Unknown Channel
    throw error;
  }
}

export async function provisionHideoutChannel(
  guild: Guild,
  categoryStore: PrivateCategoryStore,
  room: Hideout,
  mayCreate: boolean,
): Promise<{ channel: TextChannel; created: boolean } | null> {
  if (room.channelId) {
    const channel = await fetchHideoutChannel(guild, room.channelId);
    return channel ? { channel, created: false } : null;
  }
  const name = hideoutChannelName(room.id);
  const viewerIds = room.viewers.map(viewer => viewer.id);
  if (mayCreate) {
    const categoryId = await ensurePrivateCategory(guild, categoryStore, HIDEOUT_CATEGORY);
    const channel = await createPrivateChannel(guild, { categoryId, name, viewerIds, reason: "hideout opened" });
    return { channel, created: true };
  }
  // The persisted request ID gives us an address even if the create response was lost.
  const categoryId = categoryStore.categoryId();
  if (!categoryId) return null;
  const channels = await guild.channels.fetch();
  const matches = [...channels.values()].filter(
    (channel): channel is TextChannel => channel?.type === ChannelType.GuildText && channel.parentId === categoryId && channel.name === name,
  );
  if (matches.length !== 1) return null;
  const [channel] = matches;
  await channel.permissionOverwrites.set(privateChannelOverwrites(guild, viewerIds), "hideout recovered");
  return { channel, created: false };
}

export async function sendHideoutGuidance(channel: TextChannel, requestId: string, created: boolean): Promise<string> {
  if (!created) {
    const botId = channel.client.user.id;
    let before: string | undefined;
    // A missing send receipt is ambiguous. Look for the Bot's guide before issuing another send.
    for (;;) {
      const messages = await channel.messages.fetch({ limit: HISTORY_PAGE_SIZE, before, cache: false });
      const existing = messages.find(message => message.author.id === botId && message.content === GUIDANCE);
      if (existing) return existing.id;
      if (messages.size < HISTORY_PAGE_SIZE) break;
      const oldest = [...messages.keys()].reduce((a, b) => BigInt(a) < BigInt(b) ? a : b);
      if (before === oldest) throw new Error("hideout guidance history did not advance");
      before = oldest;
    }
  }
  const message = await channel.send({
    content: GUIDANCE, allowedMentions: { parse: [] }, nonce: requestId, enforceNonce: true,
  });
  return message.id;
}
