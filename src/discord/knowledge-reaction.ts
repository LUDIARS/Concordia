/**
 * Discord の 📚 リアクションを記事の受付へ渡す受け口 (spec/feature/slack-knowledge-flow.md KF-9)。
 * リアクションワークフローとは別の入口で、本社のどのチャンネルでも動く。
 */
import {
  ChannelType,
  type Message,
  type MessageReaction,
  type PartialMessageReaction,
  type PartialUser,
  type User,
} from "discord.js";
import type { RequestedArticlePost } from "../knowledge-flow/article-triggers.js";
import { isKnowledgeIntakeEmoji } from "../platform/reaction-workflow-knowledge.js";

export interface DiscordKnowledgeReactionDeps {
  guildId: string;
  /** 子会社 (出張先) の Bot では何もしない。 */
  subsidiary: boolean;
  isWatched: (channelId: string) => boolean;
  receive: (post: RequestedArticlePost, botUser: string | null) => void;
  /** 押した人が取り込みを指示できるか。 未注入は deny (fail-closed)。 */
  isIntakeUserAllowed?: (userId: string) => boolean;
  recordStaffAccess?: (input: { userId: string; displayName?: string }) => void;
  log: (message: string) => void;
}

/** 投稿から受付内容を組む。 `watchKey` は受付を束ねるチャンネル (スレッドは親)。 */
export function discordArticlePost(guildId: string, message: Message, watchKey: string): RequestedArticlePost {
  const team = "discord:" + guildId;
  return {
    team,
    channel: team + ":" + watchKey,
    ts: message.id,
    thread: message.channel.isThread()
      ? "thread:" + message.channelId
      : "post:" + message.channelId + ":" + message.id,
    text: message.content,
    user: message.author.id,
  };
}

export async function receiveDiscordKnowledgeReaction(
  deps: DiscordKnowledgeReactionDeps,
  reaction: MessageReaction | PartialMessageReaction,
  user: User | PartialUser,
): Promise<void> {
  // 絵文字とギルドは partial でも分かるので、無関係なリアクションでは何も取得しない。
  if (deps.subsidiary || user.bot) return;
  if (reaction.emoji.id || !isKnowledgeIntakeEmoji(reaction.emoji.name ?? "")) return;
  if (reaction.message.guildId !== deps.guildId) return;

  deps.recordStaffAccess?.({
    userId: user.id,
    displayName: user.globalName?.trim() || user.username?.trim() || "",
  });
  if (deps.isIntakeUserAllowed?.(user.id) !== true) {
    deps.log(`knowledge reaction ignored unauthorized user=${user.id}`);
    return;
  }

  const message = reaction.message.partial ? await reaction.message.fetch() : reaction.message;
  if (!message.author || message.author.bot || message.webhookId || message.system || !message.content) return;
  const channel = message.channel;
  const watched = deps.isWatched(message.channelId);
  // 非公開スレッドは個別に監視登録したものだけ (KF-9)。
  if (channel.type === ChannelType.PrivateThread && !watched) return;
  const watchKey = !watched && channel.isThread() && channel.parentId ? channel.parentId : message.channelId;
  deps.receive(discordArticlePost(deps.guildId, message, watchKey), message.client.user?.id ?? null);
}
