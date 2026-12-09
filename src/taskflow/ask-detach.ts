import type { DelegationRepo, DelegationRunRow } from "../db/delegation-repo.js";
import type { DiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DelegationService } from "../delegation/service.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { scheduleTeardownLadder } from "./teardown-ladder.js";
import { createChildLogger } from "../shared/logger.js";
import { inheritDelegationRuntime } from "../delegation/continuation-runtime.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import type { LaunchOrigin } from "../personal-contract/launch-origin.js";
import { LAUNCH_ORIGIN_METADATA_KEY } from "../personal-contract/launch-origin.js";

const log = createChildLogger("ask-detach");

function args(raw: string): Record<string, unknown> {
  try {
    const parsed = JSON.parse(raw) as unknown;
    return parsed && typeof parsed === "object" && !Array.isArray(parsed)
      ? parsed as Record<string, unknown>
      : {};
  } catch {
    return {};
  }
}

/**
 * 回答での再開の起点 (spec/feature/personal-contract-auto-stop.md)。元の run が持ち主本人の起動 (self) で、
 * 回答者が持ち主と引き直せたときだけ self。それ以外 (元が無人・他人起点、Genius の自動回答、回答者不明、
 * 持ち主でない人の回答) は self-automation で、個人契約では再開しない。
 */
export function askResumeOrigin(input: {
  childLaunchOrigin: unknown;
  answeredBy: string | undefined;
  answerer: { platform: "discord" | "slack"; user_id: string } | undefined;
  authority: InputAuthorityResolver | undefined;
}): LaunchOrigin {
  if (input.childLaunchOrigin !== "self") return "self-automation";
  if (input.answeredBy !== undefined || !input.answerer) return "self-automation";
  return input.authority?.(input.answerer.platform, input.answerer.user_id) === "owner" ? "self" : "self-automation";
}

function readLaunchOrigin(metadata: string | null | undefined): unknown {
  if (!metadata) return null;
  try {
    const parsed = JSON.parse(metadata) as unknown;
    return parsed && typeof parsed === "object" ? (parsed as Record<string, unknown>)[LAUNCH_ORIGIN_METADATA_KEY] ?? null : null;
  } catch {
    return null;
  }
}

async function resume(run: DelegationRunRow, answer: string, service: DelegationService, origin: LaunchOrigin): Promise<void> {
  const result = await service.invoke({
    call_name: run.call_name,
    args: args(run.args_json),
    parent_session_id: run.parent_session_id,
    cwd: run.spawn_worktree_path ?? run.spawn_cwd ?? undefined,
    branch: run.spawn_branch ?? undefined,
    worktree: false,
    origin,
    triggered_by: `ask-resume:${run.id}`,
    ...inheritDelegationRuntime(run),
    extra_prompt: `前 run ${run.id} は質問待ちで切り離されました。回答を初回文脈として再開してください。\n\n回答: ${answer}`,
  });
  if (!result.ok) throw new Error(result.error);
}
export function startAskDetachWatch(input: { sessions: SessionsRepo; runs: DelegationRepo; questions: DiscordPendingQuestionsRepo; service: DelegationService; inputAuthority?: InputAuthorityResolver; detachSec?: number; intervalMs?: number; nowSec?: () => number }): { stop(): void } {
  const detachSec = input.detachSec ?? Number(process.env.CONCORDIA_ASK_DETACH_SEC ?? 1800);
  if (!Number.isFinite(detachSec) || detachSec <= 0) throw new Error("invalid ask detach interval");
  const nowSec = input.nowSec ?? (() => Math.floor(Date.now() / 1000));
  const scan = async (): Promise<void> => {
    const now = nowSec();
    for (const run of await input.runs.listActiveRuns()) {
      if (!run.child_session_id) continue;
      const question = await input.questions.findLatestUnanswered(run.child_session_id);
      if (!question || now - question.ts < detachSec) continue;
      await input.questions.appendQuestionNotice(question.id, "回答すると新しい run で再開します");
      await input.runs.updateRunStatus(run.id, "blocked", `awaiting_question:${question.id}`);
      const session = await input.sessions.findSession(run.child_session_id);
      if (!session) continue;
      await input.sessions.mergeMetadata(session.id, { ask_detached_run_id: run.id, ask_detached_question_id: question.id });
      await input.sessions.appendEvent({ session_id: session.id, ts: now, kind: "ask_detached", payload: { run_id: run.id, question_id: question.id, note: "回答すると新しい run で再開します" } });
      await scheduleTeardownLadder(input.sessions, session, `ask-detach:${run.id}`, now);
    }
  };
  const onAnswered = async (event: Extract<ConcordiaEvent, { type: "question.answered" }>): Promise<void> => {
    const run = (await input.runs.recentRuns(500)).find((candidate) => candidate.status === "blocked" && candidate.child_session_id === event.target_session_id && candidate.error === `awaiting_question:${event.question_id}`);
    if (!run) return;
    const origin = askResumeOrigin({
      childLaunchOrigin: readLaunchOrigin((await input.sessions.findSession(event.target_session_id))?.metadata),
      answeredBy: event.answered_by,
      answerer: event.answerer,
      authority: input.inputAuthority,
    });
    // self 以外は委託側 (refuseLaunch) でも断るが、ここで先に止めて run を作らない。
    if (origin !== "self") {
      log.info({ run_id: run.id, origin }, "ask detach resume skipped (personal contract)");
      return;
    }
    await resume(run, event.answer_text, input.service, origin);
  };
  const unsubscribe = eventBus.subscribe((event) => {
    if (event.type !== "question.answered") return;
    return onAnswered(event).catch((error) => log.warn({ error, question_id: event.question_id }, "ask detach resume failed"));
  });
  // 前の走査が DB 待ちで終わっていなければ重ねて回さない。
  let scanning = false;
  const tick = (): void => {
    if (scanning) return;
    scanning = true;
    void scan()
      .catch((error) => log.warn({ error }, "ask detach scan failed"))
      .finally(() => { scanning = false; });
  };
  const timer = setInterval(tick, input.intervalMs ?? 30_000); timer.unref?.();
  return { stop: () => { clearInterval(timer); unsubscribe(); } };
}
