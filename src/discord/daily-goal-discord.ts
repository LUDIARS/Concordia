/**
 * デイリーゴールの Discord 面: 入口チャンネル、 カードの配達 (1 ゴール 1 message の編集・9:00 の通知・
 * 4:00 のまとめ)、 不調の通知の配達、 停止・まとめ再送の操作、 投稿の受付 (daily-goal-post-intake)。
 *
 * @implements spec/feature/daily-goal-run.md — 1. 投稿 / 4. カードの更新 / 5. 不調の通知 / 6. 人間の停止 / 7. 9:00 の通知 / 8. まとめの投稿と再送 / CC-DG-INV-01 / CC-DG-INV-12
 *
 * 新規投稿は intent を先に保存してから送る。 結果不明は marker で既存投稿を照合し、
 * 見つからない間は同じカードを再送しない (sprint-dialogues の CC-SD-04 と同じ扱い)。
 * 不調の通知はゴールのスレッドへ (無ければカードへの返信で) 送り、 結果不明は再送しない。
 */

import { createHash } from "node:crypto";
import { ChannelType, type Guild, type Interaction, type Message, type TextChannel } from "discord.js";
import type { DiscordConfigRepo } from "../db/discord-repo.js";
import type { DailyGoalSurfacePort } from "../daily-goal-run/surface-port.js";
import type { DailyGoalCard } from "../daily-goal-run/repository.js";
import { createDailyGoalPostIntake } from "./daily-goal-post-intake.js";
import {
  DAILY_GOAL_RESEND_PREFIX,
  DAILY_GOAL_STOP_PREFIX,
  cardMarker,
  renderDaySummaryCard,
  renderGoalCard,
  renderProgressAlert,
  renderReminderCard,
} from "./daily-goal-card-render.js";
import { definiteDiscordRejection } from "./sprint-dialogues-surface.js";

export const DAILY_GOAL_CHANNEL_NAME = "デイリーゴール";
const CHANNEL_CONFIG_KEY = "daily_goal_channel_id";

/** 入口チャンネルを用意し、 説明 (topic) を投稿の書き方にそろえる。 */
async function ensureChannel(guild: Guild, config: DiscordConfigRepo, topic: string, log: { warn(message: string): void }): Promise<TextChannel> {
  const saved = config.get(CHANNEL_CONFIG_KEY);
  const known = saved ? guild.channels.cache.get(saved) : [...guild.channels.cache.values()].find((c) => c.type === ChannelType.GuildText && c.name === DAILY_GOAL_CHANNEL_NAME);
  const channel: TextChannel = known?.type === ChannelType.GuildText ? known : await guild.channels.create({
    name: DAILY_GOAL_CHANNEL_NAME, type: ChannelType.GuildText, topic,
  });
  // デイリーゴールはカテゴリを持たないチャンネル (2026-10-10 neco 指示)。
  if (channel.parentId) await channel.setParent(null, { reason: "daily goal channel moved out of category" });
  if (channel.topic !== topic) await channel.setTopic(topic).catch((error) => log.warn(`daily goal channel topic update failed: ${String(error)}`));
  await config.set(CHANNEL_CONFIG_KEY, channel.id);
  return channel;
}

export interface DailyGoalDiscord {
  handlesInteraction(interaction: Interaction): boolean;
  interaction(interaction: Interaction): Promise<void>;
  /** デイリーゴールチャンネル (とその中のスレッド) の投稿か。 */
  handlesMessage(message: Message): boolean;
  message(message: Message): Promise<void>;
  messageUpdated(message: Message): Promise<void>;
  stop(): void;
}

export async function startDailyGoalDiscord(input: {
  guild: Guild; config: DiscordConfigRepo; port: DailyGoalSurfacePort;
  log: { warn(message: string): void };
}): Promise<DailyGoalDiscord> {
  const { port, guild } = input;
  const channel = await ensureChannel(guild, input.config, port.channelTopic(), input.log);
  const intake = createDailyGoalPostIntake({ guild, channelId: channel.id, port, log: input.log });
  let stopped = false;
  let busy = false;

  const render = async (card: DailyGoalCard) => {
    const content = await port.cards.content(card, Date.now());
    if (!content) return null;
    if (content.kind === "goal") return renderGoalCard(card.id, content.goalId, content.view);
    if (content.kind === "reminder") return renderReminderCard(card.id, content.view);
    return renderDaySummaryCard(card.id, content.date, content.view);
  };

  /** 結果不明の新規投稿を marker で照合する。 見つからなければ unknown のまま残す (再送しない)。 */
  const reconcileUnknown = async (): Promise<void> => {
    for (const card of await port.cards.unknown()) {
      if (stopped) return;
      const recent = await channel.messages.fetch({ limit: 100 });
      const found = [...recent.values()].find((m) => m.author.id === guild.client.user.id && !m.webhookId && m.content.endsWith(cardMarker(card.id)));
      if (found) await port.cards.saved(card.id, 0, channel.id, found.id);
    }
  };

  /** 不調の通知。 スレッドが無く、 カードもまだ投稿されていなければ次の回まで待つ。 */
  const deliverAlerts = async (): Promise<void> => {
    for (const alert of await port.alerts.pending(Date.now())) {
      if (stopped) return;
      const content = await port.alerts.content(alert);
      if (!content) continue;
      const thread = content.threadId ? await guild.channels.fetch(content.threadId).catch(() => null) : null;
      const inThread = !!thread?.isThread();
      if (!inThread && !content.cardMessageId) continue;
      if (!await port.alerts.claim(alert.id)) continue;
      const message = renderProgressAlert(content.mentionUserId, content.text);
      try {
        const posted = thread?.isThread()
          ? await thread.send(message)
          : await (await channel.messages.fetch(content.cardMessageId!)).reply(message);
        await port.alerts.sent(alert.id, posted.id);
      } catch (error) {
        if (definiteDiscordRejection(error)) await port.alerts.rejected(alert.id, String(error), Date.now());
        else await port.alerts.unknownResult(alert.id, String(error));
      }
    }
  };

  const deliver = async (): Promise<void> => {
    if (busy || stopped || !port.isEnabled()) return;
    busy = true;
    try {
      await reconcileUnknown();
      for (const card of await port.cards.pending(Date.now())) {
        if (stopped) break;
        const message = await render(card);
        if (!message) continue;
        try {
          if (card.messageId) {
            const existing = await channel.messages.fetch(card.messageId);
            await existing.edit(message);
            await port.cards.saved(card.id, card.revision, channel.id, existing.id);
            continue;
          }
          if (!await port.cards.claim(card.id, channel.id)) continue;
          const posted = await channel.send({ ...message, nonce: BigInt(`0x${createHash("sha256").update(card.id).digest("hex").slice(0, 15)}`).toString(), enforceNonce: true });
          await port.cards.saved(card.id, card.revision, channel.id, posted.id);
        } catch (error) {
          // 編集は冪等なので後で再試行する。新規投稿は明確な拒否のときだけ intent を戻す。
          if (card.messageId || definiteDiscordRejection(error)) await port.cards.rejected(card.id, String(error), Date.now());
          else await port.cards.unknownResult(card.id, String(error));
        }
      }
      await deliverAlerts();
    } catch (error) {
      if (!stopped) input.log.warn(`daily goal card delivery failed: ${String(error)}`);
    } finally { busy = false; }
  };
  const timer = setInterval(() => { void deliver(); }, 5_000);
  timer.unref?.();

  const actorOf = (i: Interaction) => ({
    userId: i.user.id, guildId: i.guildId ?? "", channelId: i.channelId ?? "", isBot: i.user.bot, isWebhook: false,
  });

  return {
    handlesInteraction: (i) => i.isButton() && i.customId.startsWith("dg:"),
    async interaction(i) {
      if (stopped || !i.isButton()) return;
      if (!port.isEnabled()) {
        await i.reply({ content: "デイリーゴールは設定で無効です。", ephemeral: true });
        return;
      }
      if (i.guildId !== guild.id || !i.channelId) return;
      try {
        if (i.customId.startsWith(DAILY_GOAL_STOP_PREFIX)) {
          const goal = await port.stop(i.customId.slice(DAILY_GOAL_STOP_PREFIX.length), actorOf(i));
          await i.reply({ content: `デイリーゴール ${goal.id} を停止しました。`, ephemeral: true });
        } else if (i.customId.startsWith(DAILY_GOAL_RESEND_PREFIX)) {
          await i.deferReply({ ephemeral: true });
          const day = await port.resendSummary(i.customId.slice(DAILY_GOAL_RESEND_PREFIX.length), actorOf(i));
          await i.editReply({ content: `${day.businessDate} のまとめを再送しました (日記: ${day.diaryState} / ノート: ${day.noteState})。` });
        } else {
          // 撤廃した候補カードのボタン。 登録は投稿でだけ行う。
          await i.reply({ content: "候補カードは廃止されました。デイリーゴールチャンネルへの投稿で登録してください。", ephemeral: true });
          return;
        }
        void deliver();
      } catch (error) {
        const content = (error as Error).message.slice(0, 1500);
        if (i.deferred) await i.editReply({ content }); else await i.reply({ content, ephemeral: true });
      }
    },
    handlesMessage: (message) => !stopped && intake.handles(message),
    message: async (message) => { if (!stopped) await intake.created(message); },
    messageUpdated: async (message) => { if (!stopped) await intake.updated(message); },
    stop() { stopped = true; clearInterval(timer); },
  };
}
