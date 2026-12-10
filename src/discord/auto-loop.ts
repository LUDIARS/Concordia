import { createHash } from "node:crypto";
import { AttachmentBuilder, SlashCommandBuilder, type Guild, type TextChannel } from "discord.js";
import type { DiscordPendingQuestionsRepo, DiscordSessionChannelsRepo } from "../db/discord-repo.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import { AUTO_LOOP_QUESTION_OWNER } from "../auto-loop/human-gate.js";
import type { AutoLoopRepository, ReportLine } from "../auto-loop/repository.js";
import { autoLoopBusinessDate } from "../auto-loop/policy.js";
import { deliveryAction } from "../auto-loop/delivery.js";
import { categoryLabel } from "../auto-loop/scope-policy.js";
import type { AnswerQuestionBody, AnswerQuestionResult } from "../platform/answer-question.js";
import type { DiscordCommandSpec } from "./command-port.js";
import { postQuestion } from "./question.js";
import { personalContractLaunchRefusal } from "../personal-contract/launch-origin.js";

/**
 * ON にしたのに巡回が始まっていないときに添える一文 (spec/feature/org-key-budget.md §12 の D9)。 値や金額は出さない。
 * 巡回を個人契約で動かさない間 (組織キーで巡回する経路ができるまで) は、 保存しても動かないことを伝える。
 */
export function autoLoopSavedOnlyNote(enabled: boolean): string {
  if (!enabled || !personalContractLaunchRefusal("self-automation")) return "";
  return "\nいまは巡回を止めているため、保存しただけで動きません。理由は WebUI の設定 (オートループ) で確かめてください。";
}

const LABELS: Record<ReportLine["phase"], string> = {
  unclear: "要件の回答待ち", approval: "重さの確認待ち", approved: "承認済み", answered: "回答済み",
  declined: "保留", implemented: "実装済み判定", reserved: "受付中", delegated: "委託受付",
  pr_submitted: "PR 提出", completed: "完了", failed: "失敗・要確認",
  preflight_ready: "事前点検済み", preflight_needed: "事前確認のカード待ち", preconfirm: "着手前の人間の判断待ち",
  preflight_confirmed: "Actio に人間の判断を記録済み",
  stopping: "停滞の打ち切り確認中", timed_out: "停滞により打ち切り",
  regression: "回帰テスト",
};

function reportText(lines: readonly ReportLine[]): string {
  return lines.map((row) => `[${row.project}] ${row.title.replace(/[\r\n]+/g, " ")} (${row.reference})\n`
    + `  ${LABELS[row.phase]} — ${row.detail.replace(/[\r\n]+/g, " / ")}`).join("\n");
}

type DiscordLoopDeps = {
  guild: Guild;
  repository: AutoLoopRepository;
  questions: DiscordPendingQuestionsRepo;
  sessions: DiscordSessionChannelsRepo;
  channelId(): string | null;
  warn(message: string): void;
};

const DELIVERY_RETRY_MS = 2 * 60 * 1000;

async function findMessage(channel: TextChannel, start: number, marker: string, botId: string): Promise<string | null | undefined> {
  let before: string | undefined;
  for (let page = 0; page < 10; page++) {
    const messages = await channel.messages.fetch({ limit: 100, ...(before ? { before } : {}), cache: false });
    const found = messages.find((message) => message.author.id === botId
      && (message.content.startsWith(marker) || message.embeds.some((embed) => embed.footer?.text === marker)));
    if (found) return found.id;
    const oldest = messages.last();
    if (!oldest || messages.size < 100 || oldest.createdTimestamp < start - 60_000) return null;
    before = oldest.id;
  }
  // The search did not reach the original attempt. A duplicate could be hidden in older history.
  return undefined;
}

async function deliver(deps: DiscordLoopDeps, key: string, marker: string,
  send: (channel: TextChannel) => Promise<string | null>, stopped: () => boolean): Promise<void> {
  const old = await deps.repository.delivery(key);
  if (old?.messageId || stopped()) return;
  const channelId = old?.channelId ?? deps.channelId();
  if (!channelId) return;
  const channel = await deps.guild.channels.fetch(channelId);
  if (!channel?.isTextBased() || !("send" in channel) || !("messages" in channel) || stopped()) return;
  const target = channel as TextChannel;
  const existing = old && deps.guild.client.user
    ? await findMessage(target, old.startedAt, marker, deps.guild.client.user.id) : undefined;
  if (stopped()) return;
  const now = Date.now();
  const reserved = old
    ? existing === null && now - old.startedAt >= DELIVERY_RETRY_MS && await deps.repository.retryDelivery(key, old.startedAt, now)
    : await deps.repository.reserveDelivery(key, channelId, now);
  const action = deliveryAction(old?.messageId ?? null, reserved, !!existing);
  const messageId = action === "send" ? await send(target) : existing;
  if (messageId) await deps.repository.delivered(key, messageId);
}

export function startAutoLoopDiscord(deps: DiscordLoopDeps): { stop(): Promise<void> } {
  let stopped = false;
  let running: Promise<void> | null = null;
  const run = async () => {
    const send = (key: string, marker: string, post: (channel: TextChannel) => Promise<string | null>) =>
      deliver(deps, key, marker, post, () => stopped)
        .catch(() => deps.warn(`オートループの配達を確認できませんでした (${key})`));
    for (const row of await deps.repository.tasks("unclear", "preconfirm")) {
      const question = row.questionId === null ? null : await deps.questions.findById(row.questionId);
      if (!question || question.answered_at !== null || question.discord_message_id) continue;
      await send(`question:${question.id}`, `question_id=${question.id}`, async (channel) => {
        await postQuestion({
          guild: deps.guild, sessionChannelsRepo: deps.sessions, pendingQuestionsRepo: deps.questions,
          log: { warn: deps.warn }, resolveTeamChannelId: () => channel.id,
        }, {
          target_session_id: AUTO_LOOP_QUESTION_OWNER, question_id: question.id,
          question: question.question, options: JSON.parse(question.options_json),
          immediate: true,
        });
        return (await deps.questions.findById(question.id))?.discord_message_id ?? null;
      });
      const delivery = await deps.repository.delivery(`question:${question.id}`);
      if (delivery?.messageId && !(await deps.questions.findById(question.id))?.discord_message_id) {
        await deps.questions.setDiscordMessageId(question.id, delivery.messageId, delivery.channelId);
      }
    }
    for (const row of await deps.repository.tasks("implemented")) {
      const key = `implemented:${row.reference}:${row.version}`;
      const marker = `オートループ 実装済み判定 ${row.reference}`;
      const versionMarker = `${marker} (${row.version.slice(0, 12)})`;
      await send(key, versionMarker, async (channel) => (await channel.send({
        content: `${versionMarker}\n${row.project} ${row.title}\n根拠\n${row.detail}\nActio で完了を判断してください。`.slice(0, 1900),
        allowedMentions: { parse: [] },
      })).id);
    }
    for (const date of await deps.repository.reportDates(autoLoopBusinessDate(Date.now()))) {
      const marker = `オートループ日報 ${date}`;
      await send(`day:${date}`, marker, async (channel) => {
        const body = reportText(await deps.repository.report(date)) || "処理したタスクは 0 件でした。";
        const nonce = createHash("sha256").update(`auto-loop:${channel.id}:${date}`).digest("hex").slice(0, 24);
        return (await channel.send({
          content: body.length < 1700 ? `${marker}\n\n${body}` : marker, nonce, enforceNonce: true,
          files: body.length < 1700 ? undefined : [new AttachmentBuilder(Buffer.from(body, "utf8"), { name: `auto-loop-${date}.txt` })],
          allowedMentions: { parse: [] },
        })).id;
      });
    }
  };
  const pulse = () => {
    if (!stopped && !running) running = run().catch(() => deps.warn("オートループの Discord 配達を処理できませんでした。"))
      .finally(() => { running = null; });
  };
  const timer = setInterval(pulse, 10_000);
  timer.unref();
  pulse();
  return { async stop() { stopped = true; clearInterval(timer); await running; } };
}

export async function answerAutoLoopQuestion(questions: DiscordPendingQuestionsRepo, repository: AutoLoopRepository,
  body: AnswerQuestionBody): Promise<AnswerQuestionResult> {
  const question = await questions.findById(body.question_id);
  if (question?.session_id !== AUTO_LOOP_QUESTION_OWNER || !await repository.ownsQuestion(body.question_id)) {
    return { ok: false, status: 404, error: "質問が見つかりません。" };
  }
  if (question.answered_at !== null || question.closed_at != null) {
    return { ok: false, status: 409, error: "回答済みの質問です。" };
  }
  const options = JSON.parse(question.options_json) as Array<{ label: string }>;
  if ("answer_index" in body && options[body.answer_index]) {
    const answer = options[body.answer_index]!.label;
    await questions.markAnswered(question.id, body.answer_index, answer);
    return { ok: true, answer_text: answer };
  }
  if ("other_text" in body && options.length === 0 && body.other_text.trim()) {
    await questions.markAnsweredOther(question.id, body.other_text);
    return { ok: true, answer_text: body.other_text };
  }
  return { ok: false, status: 400, error: "カードの選択肢を選ぶか、要件の回答を入力してください。" };
}

export interface AutoLoopDiscordControls {
  repository: AutoLoopRepository;
  projects: Pick<ProjectCodesRepo, "findByCode">;
  listCategories?(): Promise<string[]>;
  canManage(userId: string): boolean;
}

export const autoLoopCommand: DiscordCommandSpec = {
  builder: new SlashCommandBuilder().setName("auto-loop").setDescription("オートループの対象を切り替える")
    .addBooleanOption((option) => option.setName("enabled").setDescription("有効にする").setRequired(true))
    .addStringOption((option) => option.setName("project").setDescription("プロジェクトコード"))
    .addStringOption((option) => option.setName("category").setDescription("Actio カテゴリのラベル"))
    .addStringOption((option) => option.setName("mode").setDescription("モード (スタンピード: 全プロジェクトを新しい順に 5 件同時)")
      .addChoices({ name: "スタンピード", value: "stampede" })),
  async execute(interaction, deps) {
    const controls = deps.autoLoop;
    if (deps.subsidiaryId || !controls?.canManage(interaction.user.id)) {
      await interaction.reply({ content: "オートループを操作する権限がありません。", ephemeral: true });
      return;
    }
    const code = interaction.options.getString("project");
    const rawCategory = interaction.options.getString("category");
    const mode = interaction.options.getString("mode");
    if ([code, rawCategory, mode].filter(value => value !== null).length !== 1) {
      await interaction.reply({ content: "プロジェクト・カテゴリ・モードのどれか一つを指定してください。", ephemeral: true });
      return;
    }
    const enabled = interaction.options.getBoolean("enabled", true);
    if (mode !== null) {
      if (mode !== "stampede") {
        await interaction.reply({ content: "選択肢にあるモードを指定してください。", ephemeral: true });
        return;
      }
      await controls.repository.setStampede(enabled);
      await interaction.reply({ content: `スタンピードモードを ${enabled ? "ON" : "OFF"} にしました。${autoLoopSavedOnlyNote(enabled)}`, ephemeral: true });
      return;
    }
    if (rawCategory !== null) {
      const category = categoryLabel(rawCategory);
      if (!category) {
        await interaction.reply({ content: "Actio にあるカテゴリのラベルを指定してください。", ephemeral: true });
        return;
      }
      if ((await controls.repository.enabledCategories()).has(category)) {
        await controls.repository.setCategoryEnabled(category, enabled);
        await interaction.reply({ content: `カテゴリ「${category}」を ${enabled ? "ON" : "OFF"} にしました。${autoLoopSavedOnlyNote(enabled)}`,
          allowedMentions: { parse: [] }, ephemeral: true });
        return;
      }
      await interaction.deferReply({ ephemeral: true });
      let labels: string[];
      try {
        if (!controls.listCategories) throw new Error("Actio category reader unavailable");
        labels = await controls.listCategories();
      } catch {
        await interaction.editReply("Actio のカテゴリ一覧を取得できませんでした。");
        return;
      }
      if (!labels.includes(category)) {
        await interaction.editReply("Actio にあるカテゴリのラベルを指定してください。");
        return;
      }
      await controls.repository.setCategoryEnabled(category, enabled);
      await interaction.editReply({ content: `カテゴリ「${category}」を ${enabled ? "ON" : "OFF"} にしました。${autoLoopSavedOnlyNote(enabled)}`,
        allowedMentions: { parse: [] } });
      return;
    }
    const project = code ? controls.projects.findByCode(code) : undefined;
    if (!project) {
      await interaction.reply({ content: "登録済みのプロジェクトコードを指定してください。", ephemeral: true });
      return;
    }
    await controls.repository.setEnabled(project.code, enabled);
    await interaction.reply({ content: `[${project.code}] オートループを ${enabled ? "ON" : "OFF"} にしました。${autoLoopSavedOnlyNote(enabled)}`, ephemeral: true });
  },
};
