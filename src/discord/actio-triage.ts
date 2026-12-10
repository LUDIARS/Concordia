import { AttachmentBuilder, ChannelType, type Guild } from "discord.js";
import { makeDiscordPendingQuestionsRepo, type DiscordPendingQuestionsRepo, type DiscordSessionChannelsRepo } from "../db/discord-repo.js";
import type { AnswerQuestionBody, AnswerQuestionResult } from "../platform/answer-question.js";
import type { TriageRepository } from "../taskflow/triage-repository.js";
import { summarizeTriage } from "../taskflow/triage-report.js";
import { TRIAGE_QUESTION_OPTIONS, TRIAGE_QUESTION_OWNER, type TriageRuntime } from "../taskflow/triage-runtime.js";
import { startSupervisedInterval } from "../shared/loop-bulkhead.js";
import { postQuestion } from "./question.js";

export interface TriageDiscordControls {
  repository: TriageRepository;
  runtime: Pick<TriageRuntime, "read">;
  canRun(): boolean;
  webBase?: string;
}

export function confirmationChecksheetNotice(date: string, webBase?: string): string {
  const path = `/taskflow/confirmations?date=${date}`;
  return webBase ? `確認チェックシート <${new URL(path, webBase).href}>`
    : `確認チェックシートは外部から開けません。Cc のローカル Web で \`${path}\` を開いてください。`;
}

export async function answerTriageQuestion(deps: TriageDiscordControls, questions: DiscordPendingQuestionsRepo,
  body: AnswerQuestionBody, actor: string): Promise<AnswerQuestionResult> {
  const row = await questions.findById(body.question_id);
  if (!deps.canRun() || row?.session_id !== TRIAGE_QUESTION_OWNER) return { ok: false, status: 404, error: "質問が見つかりません。" };
  if (row.answered_at !== null || row.closed_at != null) return { ok: false, status: 409, error: "回答済みです。" };
  if (!("answer_index" in body) || ![0, 1].includes(body.answer_index)) {
    return { ok: false, status: 400, error: "カードの選択肢から回答してください。" };
  }
  const index = body.answer_index;
  const option = TRIAGE_QUESTION_OPTIONS[index]!;
  const decision = index === 0 ? "approved" : "held";
  // 回答の行は判断と同じトランザクションで書く。
  const saved = await deps.repository.decide(row.id, actor, decision, (tx) => makeDiscordPendingQuestionsRepo(tx).markAnswered(row.id, index, option));
  return saved ? { ok: true, answer_text: option } : { ok: false, status: 409, error: "この整理案は既に処理されています。" };
}

export function startTriageDiscord(deps: TriageDiscordControls & {
  guild: Guild;
  questions: DiscordPendingQuestionsRepo;
  sessions: DiscordSessionChannelsRepo;
  channelId(): string | null;
  warn(message: string): void;
}): { stop(): Promise<void> } {
  let stopped = false;
  let running: Promise<void> | null = null;
  const deliver = async () => {
    if (stopped || !deps.canRun()) return;
    const channelId = deps.channelId();
    const day = await deps.runtime.read();
    if (!channelId || !day?.summary || !day.report || day.delivery === "unconfirmed") return;
    const cards = day.proposals.filter(proposal => proposal.decision === "pending" && !proposal.cardClaimed);
    const results = day.proposals.filter(proposal => (proposal.decision === "finished" || proposal.interrupted) && !proposal.resultClaimed);
    if (day.delivery === "sent" && cards.length + results.length === 0) return;
    const channel = await deps.guild.channels.fetch(channelId);
    if (!channel || channel.type !== ChannelType.GuildText || stopped || !deps.canRun()) return;
    if (await deps.repository.claimDelivery(day.date)) {
      const url = `/v1/admin/taskflow-triage?date=${day.date}`;
      const summary = summarizeTriage(day.report, false);
      await channel.send({
        content: `${summary.split("\n").slice(0, 3).join("\n")}\n${confirmationChecksheetNotice(day.date, deps.webBase)}\nAPI ${url}`.slice(0, 1900),
        files: [new AttachmentBuilder(Buffer.from(summary, "utf8"), { name: `actio-triage-${day.date}.txt` })],
        allowedMentions: { parse: [] },
      });
      await deps.repository.sent(day.date);
    } else if ((await deps.repository.day(day.date))?.delivery !== "sent") return;

    for (const proposal of cards) {
      if (stopped || !deps.canRun()) return;
      const detail = proposal.items.slice(0, 8).map(item =>
        `- actio:${item.task} ${item.title.replace(/[\r\n]+/g, " ").slice(0, 120)}${item.keep ? ` (保持 actio:${item.keep})` : ""}`).join("\n");
      const body = [
        `[${proposal.project}] ${proposal.label} ${proposal.items.length} 件を閉じますか？`,
        `整理案 ${proposal.id}。固定対象の全件は添付の棚卸しと API で確認できます。`,
        detail,
      ].join("\n").slice(0, 2800);
      // 質問の行はカードを取るのと同じトランザクションで書く。
      const id = await deps.repository.claimCard(proposal.id, async (tx) => (await makeDiscordPendingQuestionsRepo(tx).insert({
        session_id: TRIAGE_QUESTION_OWNER, providerRequestId: proposal.id, question: body, options: TRIAGE_QUESTION_OPTIONS,
      })).id);
      if (id === null) continue;
      try {
        await postQuestion({
          guild: deps.guild, pendingQuestionsRepo: deps.questions, sessionChannelsRepo: deps.sessions,
          log: { warn: deps.warn }, resolveTeamChannelId: () => channel.id,
        }, { target_session_id: TRIAGE_QUESTION_OWNER, question_id: id, question: body, options: TRIAGE_QUESTION_OPTIONS, immediate: true });
        if (!(await deps.questions.findById(id))?.discord_message_id) deps.warn(`Actio 棚卸しの質問カードを確認できませんでした (${proposal.id})`);
      } catch {
        deps.warn(`Actio 棚卸しの質問カードを確認できませんでした (${proposal.id})`);
      }
    }
    for (const result of results) {
      if (stopped || !deps.canRun()) return;
      if (!(await deps.repository.claimResultNotice(result.id))) continue;
      await channel.send({
        content: `Actio 棚卸し [${result.project}] ${result.label}\n整理案 ${result.id}\n`
          + `閉鎖確認 ${result.cancelled} 件 / 変更済み ${result.changed} 件 / 結果不明 ${result.unknown} 件`,
        allowedMentions: { parse: [] },
      });
    }
  };
  const timer = startSupervisedInterval("actio-triage-discord", () => {
    if (!running && !stopped) running = deliver().finally(() => { running = null; });
    return running;
  }, { intervalMs: 30_000, initialDelayMs: 1_000, log: { warn: deps.warn } });
  return { async stop() { stopped = true; timer.stop(); await running?.catch(() => undefined); } };
}
