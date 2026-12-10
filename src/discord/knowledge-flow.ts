import { ChannelType, PermissionFlagsBits, type Client, type Message, type MessageReaction, type PartialMessage,
  type PartialMessageReaction, type PartialUser, type User } from "discord.js";
import type { DbPort } from "../db/port/types.js";
import { createAutoArticleInbox, createRequestedArticleInbox } from "../knowledge-flow/article-triggers.js";
import { discordArticlePost, receiveDiscordKnowledgeReaction, type DiscordKnowledgeReactionDeps } from "./knowledge-reaction.js";
import { initializeLedger } from "../knowledge-flow/article-ledger.js";
import { threadMaterials } from "../knowledge-flow/thread-materials.js";
import { startThreadDelivery } from "../knowledge-flow/thread-delivery.js";
import { parseWatchTarget, watchedChannels } from "../knowledge-flow/watched-channels.js";

export type DiscordArticleFlowOptions =
  Pick<DiscordKnowledgeReactionDeps, "subsidiary" | "isIntakeUserAllowed" | "log">;

/**
 * Discord の記事の受付 (spec/feature/slack-knowledge-flow.md)。 監視先の判定 (`monitored`) は同期で答えるので、
 * 監視先の写し (`watchedChannels`) を読み、 `startDelivery` の間は写しを定期に読み直す。
 */
export async function discordArticleFlow(db: DbPort, client: Client, guild: string,
  options: DiscordArticleFlowOptions = { subsidiary: false, log: () => {} }) {
  const subscriptions = watchedChannels(db);
  const prefix = "discord:" + guild + ":";
  const inbox = createAutoArticleInbox(db, [], (team, channel) =>
    team === "discord:" + guild && channel.startsWith(prefix) && subscriptions.has("discord",guild,channel.slice(prefix.length)),
    () => subscriptions.autoReceive());
  const requested = createRequestedArticleInbox(db);
  await initializeLedger(db);
  await subscriptions.ready;

  function monitored(message: Message | PartialMessage): string | null {
    if (message.guildId !== guild || !message.channel) return null;
    if (subscriptions.has("discord",guild,message.channelId)) return message.channelId;
    const channel = message.channel;
    return channel.isThread() && channel.type !== ChannelType.PrivateThread && channel.parentId && subscriptions.has("discord",guild,channel.parentId) ? channel.parentId : null;
  }

  return {
    monitored,
    async receive(message: Message, old?: Message | PartialMessage): Promise<void> {
      if (!message.author || message.author.bot || message.webhookId || !message.content) return;
      const watch = monitored(message);
      if (!watch) return;
      const { team, channel, ts, text, user, thread } = discordArticlePost(guild, message, watch);
      const post = { ts, text, user, thread_ts: thread };
      const event = old ? {subtype:"message_changed",message:post,previous_message:{text:old.content??""}} : post;
      await inbox(team, message.id+":"+(message.editedTimestamp??"new"), {...event,channel},client.user?.id??null);
    },
    /** 📚 リアクションの受付 (KF-9)。 監視登録の有無と自動受付の設定に依らない。 */
    react(reaction: MessageReaction | PartialMessageReaction, user: User | PartialUser): Promise<void> {
      return receiveDiscordKnowledgeReaction({
        ...options, guildId: guild, receive: requested,
        isWatched: channelId => subscriptions.has("discord", guild, channelId),
      }, reaction, user);
    },
    async command(message: Message): Promise<void> {
      if (message.author.bot || message.webhookId) return;
      const match = /^ナレッジ監視\s+(登録|解除)(?:\s+(\S+))?\s*$/.exec(message.content);
      if (!match) return;
      if (!message.member?.permissions.has(PermissionFlagsBits.ManageGuild)) {
        await message.reply("監視先の変更にはサーバー管理権限が必要です。"); return;
      }
      const target = match[2] ? parseWatchTarget(match[2]) : {platform:"discord" as const,team:guild,channel:message.channelId};
      if (!target || target.platform!=="discord" || target.team!==guild) {
        await message.reply("このサーバーのチャンネルリンクを指定してください。"); return;
      }
      await subscriptions.change(target,match[1]==="登録");
      const trigger = match[1] !== "登録" ? "" : subscriptions.autoReceive()
        ? "\n自動受付がオンなので、このチャンネルの投稿の記事 URL を取り込みます。"
        : "\n記事の URL がある投稿に 📚 を付けると取り込みます (自動受付はオフです)。";
      await message.reply({content:"記事の監視を"+match[1]+"しました。 <#"+target.channel+">"+trigger,allowedMentions:{parse:[]}});
    },
    startDelivery(warn: (message:string)=>void): () => Promise<void> {
      const stopRefresh = subscriptions.startRefresh(warn);
      const stopDelivery = startThreadDelivery(db,async (_channel, destination, text, notice)=>{
        const [kind,channelId,messageId]=destination.split(":");
        const source=await client.channels.fetch(channelId);
        if (!source || !("guildId" in source) || source.guildId!==guild) throw new Error("Article reply channel unavailable");
        const files=(await threadMaterials(db,notice)).map(doc=>({name:doc.name,attachment:Buffer.from(doc.markdown,"utf8")}));
        const options={content:text,allowedMentions:{parse:[] as never[]},...(files.length?{files}:{})};
        if (kind==="thread" && source.isThread()) {await source.send(options);return;}
        if (kind!=="post" || !source.isTextBased() || !("messages" in source)) throw new Error("Article thread unavailable");
        const post=await source.messages.fetch(messageId);
        const thread=post.thread ?? (post.hasThread ? await client.channels.fetch(post.id) : await post.startThread({name:"記事レビュー "+messageId}));
        if (!thread?.isThread() || thread.parentId!==channelId) throw new Error("Article thread unavailable");
        await thread.send(options);
      },warn,guild);
      return async () => { await Promise.all([stopRefresh(), stopDelivery()]); };
    }
  };
}
