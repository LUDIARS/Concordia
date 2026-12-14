import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import type Database from "better-sqlite3";
import type { ConfirmIntakeDeps } from "../release/confirm-intake.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DelegationRepo, DelegationRunRow } from "../db/delegation-repo.js";
import type { PrRecordsRepo } from "../db/pr-records-repo.js";
import type { TaskStore } from "./store.js";
import type { RevisorLocalPrReader } from "../pr/revisor-client.js";
import { CompletionBlackbox } from "./completion-blackbox.js";
import { findSessionLocalPr, findSessionPr, runGoalMachine } from "./goal-machine.js";
import { checkResidual } from "./residual-blackbox.js";
import { eventBus } from "../events.js";
import { finishAutonomousTaskflow } from "./session-end.js";
import type { PendingQuestionProbe } from "../control/pending-question-blocker.js";
import { startTeardownLadderWatch } from "./teardown-ladder.js";
import type { SessionRow } from "../shared/types.js";
import type { DiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import type { DelegationService } from "../delegation/service.js";
import { startAskDetachWatch } from "./ask-detach.js";
import { isWaitingForHumanResponse } from "../control/human-response-confirmation.js";
import { claimHumanResponseConfirmation } from "../control/human-response-confirmation.js";
import { notifyUserDecision } from "./notify.js";
import { readSubsidiaryId } from "../shared/subsidiary-id.js";
import { createChildLogger } from "../shared/logger.js";
import { describeTaskflowFailure } from "./failure.js";
import { taskflowFailureLogFields } from "./failure-diagnostics.js";
import { recordTaskflowFailure, type TaskflowFailureOperation } from "./failure-record.js";
import { syncTaskSessionAssignment } from "./session-assignment.js";
import { syncSessionPrEvidence } from "./sync-pr-evidence.js";
import { dispatchWorkMerge } from "./project-work-dispatch.js";
import { workProjects } from "./project-work-actions.js";
import { sessionWorkingRepoPath } from "../control/session-working-repo.js";

const log = createChildLogger("taskflow-runtime");

export interface TaskflowRuntimeDeps {
  db: Database.Database;
  sessions: SessionsRepo;
  delegation: DelegationRepo;
  prs: PrRecordsRepo;
  store: TaskStore;
  confirm: ConfirmIntakeDeps;
  /** Revisor local PR の読み取り口。 未注入なら GitHub PR のみで判断する (従来互換)。 */
  revisor?: RevisorLocalPrReader;
  mentionUserId: () => string | null;
  /** 未回答の質問があるセッションには自動 inject を送らない (blocker)。 */
  hasPendingQuestion?: PendingQuestionProbe;
  endSession?: (session: SessionRow, reason: string) => Promise<unknown>;
  pendingQuestions?: DiscordPendingQuestionsRepo;
  delegationService?: DelegationService;
  /** 持ち主の判定器。質問待ちで切り離した委託を回答で再開してよいかに使う。未注入なら再開しない。 */
  inputAuthority?: InputAuthorityResolver;
}

export class TaskflowRuntime {
  private readonly completion: CompletionBlackbox;
  constructor(private readonly deps: TaskflowRuntimeDeps) { this.completion = new CompletionBlackbox(deps.db); }

  async handleCompletedRun(run: DelegationRunRow): Promise<void> {
    const sessionId = run.child_session_id ?? run.parent_session_id;
    if (!sessionId) return;
    await syncSessionPrEvidence({ ...this.deps, sessionId });
    const goalOutcome = await runGoalMachine({ sessionId, sessions: this.deps.sessions, prs: this.deps.prs, confirm: this.deps.confirm, revisor: this.deps.revisor, mentionUserId: this.deps.mentionUserId() });
    const residualOutcome = await checkResidual({ sessionId, sessions: this.deps.sessions, store: this.deps.store, mentionUserId: this.deps.mentionUserId(), hasPendingQuestion: this.deps.hasPendingQuestion });
    if (!run.child_session_id) return;
    await finishAutonomousTaskflow({
      sessionId,
      sessions: this.deps.sessions,
      taskflowRun: run,
      goalOutcome,
      residualOutcome,
      hasPendingQuestion: this.deps.hasPendingQuestion,
    });
  }

  start(): { stop(): void } {
    const unsubscribe = eventBus.subscribe((event) => {
      if (event.type === "session.started" || event.type === "session.ended") {
        void syncTaskSessionAssignment({ ...this.deps, sessionId: event.session_id, ended: event.type === "session.ended" })
          .catch((error: unknown) => this.reportFailure(event.session_id, "session-assignment", error));
        return;
      }
      if (event.type === "session.event" && ["final_answer", "summary"].includes(event.kind)) {
        void this.handleInteractiveCompletion(event.session_id).catch((error: unknown) => this.reportFailure(event.session_id, "interactive-completion", error));
        return;
      }
      // Revisor の審査終局通知 (session.inject, source="revisor")。 auto-merge は
      // セッションの final_answer より後に来うるため、 ここでもゴール判断を発火しないと
      // 「local PR がマージされたのに confirm キューに入らない」接続断が残る。
      // runGoalMachine 側の intake は冪等なので二重発火しても confirm は増えない。
      if (event.type === "session.inject" && event.source === "revisor") {
        void this.handleProjectWorkMerge(event.target_session_id)
          .catch((error: unknown) => log.warn(
            `project work merge delivery failed for ${event.target_session_id}: ${error instanceof Error ? error.name : "unknown"}`));
        return this.handleRevisorNotice(event.target_session_id).catch((error: unknown) => this.reportFailure(event.target_session_id, "revisor-notice", error));
      }
    });
    const ladder = this.deps.endSession ? startTeardownLadderWatch({ sessions: this.deps.sessions, endSession: this.deps.endSession }) : null;
    const askDetach = this.deps.pendingQuestions && this.deps.delegationService
      ? startAskDetachWatch({ sessions: this.deps.sessions, runs: this.deps.delegation, questions: this.deps.pendingQuestions, service: this.deps.delegationService, inputAuthority: this.deps.inputAuthority }) : null;
    return { stop: () => { unsubscribe(); ladder?.stop(); askDetach?.stop(); } };
  }

  private async handleProjectWorkMerge(sessionId: string): Promise<void> {
    if (this.deps.revisor && (await workProjects()).length) {
      const merged = await findSessionLocalPr({ sessionId, sessions: this.deps.sessions, revisor: this.deps.revisor });
      if (merged?.status === "merged") {
        await dispatchWorkMerge(merged.repository, merged.baseRef, merged.headRef);
      }
    }
  }

  private async handleRevisorNotice(sessionId: string): Promise<void> {
    await syncSessionPrEvidence({ ...this.deps, sessionId });
    const taskflowRun = await this.deps.delegation.findRunByChildSession(sessionId);
    // 先に「マージ済みか」だけを確かめる。 failed / action_required の通知でゴール判断を
    // 走らせると、 判断途中の notify (pr-decision メンション等) が修正待ちのセッションに
    // 二重で刺さる。 マージ済みの時だけ本経路 (confirm キュー + 残作業) へ合流する。
    const pr = await findSessionPr({ sessionId, sessions: this.deps.sessions, prs: this.deps.prs });
    const localPr = this.deps.revisor
      ? await findSessionLocalPr({ sessionId, sessions: this.deps.sessions, revisor: this.deps.revisor })
      : null;
    if (pr?.state !== "merged" && localPr?.status !== "merged") return;
    const session = await this.deps.sessions.findSession(sessionId);
    if (session && this.deps.store.updateStatus) {
      const subsidiaryId = readSubsidiaryId(session.metadata);
      const tasks = await this.deps.store.findForProject(sessionWorkingRepoPath(session), ["delegated"], subsidiaryId);
      for (const task of tasks) {
        const ownsRun = taskflowRun && task.runtime?.delegation_run_id === taskflowRun.id;
        const ownsPr = !task.runtime?.delegation_run_id && task.runtime?.source_session === sessionId
          && pr && task.runtime?.pr_number === pr.number;
        if (!ownsRun && !ownsPr) continue;
        await this.deps.store.updateStatus(task.repoPath, task.path, "done", subsidiaryId);
      }
    }
    const goalOutcome = await runGoalMachine({ sessionId, sessions: this.deps.sessions, prs: this.deps.prs, confirm: this.deps.confirm, revisor: this.deps.revisor, mentionUserId: this.deps.mentionUserId() });
    const residualOutcome = await checkResidual({ sessionId, sessions: this.deps.sessions, store: this.deps.store, mentionUserId: this.deps.mentionUserId(), hasPendingQuestion: this.deps.hasPendingQuestion });
    if (!taskflowRun) return;
    await finishAutonomousTaskflow({ sessionId, sessions: this.deps.sessions, taskflowRun, goalOutcome, residualOutcome, hasPendingQuestion: this.deps.hasPendingQuestion });
  }

  private async handleInteractiveCompletion(sessionId: string): Promise<void> {
    await syncSessionPrEvidence({ ...this.deps, sessionId });
    // The answer to an automatic confirmation is not new human work. Avoid both
    // repeated completion/PR questions and another residual sweep until input arrives.
    if (await isWaitingForHumanResponse(this.deps.sessions, sessionId)) return;
    if (await this.deps.delegation.findRunByChildSession(sessionId)) return;
    const events = await this.deps.sessions.recentEvents(sessionId, 100);
    const latest = events.find((event) => event.kind === "final_answer" || event.kind === "summary");
    let payload: Record<string, unknown> = {};
    try { payload = latest ? JSON.parse(latest.payload) as Record<string, unknown> : {}; } catch { /* empty */ }
    const finalText = [payload.text, payload.summary].find((value): value is string => typeof value === "string") ?? "";
    const commandText = events.map((event) => event.payload).join("\n");
    const pr = await findSessionPr({ sessionId, sessions: this.deps.sessions, prs: this.deps.prs });
    // Revisor 運用は push しないため、 GitHub PR も push 痕跡も無い実装完了が普通に
    // 起きる。 local PR の状態を completion 黒箱の prState として補完しないと、
    // seed rule (push/diff 無し → not-implementation) に誤って落ちる。
    const localPr = !pr && this.deps.revisor
      ? await findSessionLocalPr({ sessionId, sessions: this.deps.sessions, revisor: this.deps.revisor })
      : null;
    const localPrState = localPr?.status === "merged" ? "merged" : localPr ? "open" : null;
    const report = await this.deps.sessions.findReport(sessionId);
    let bullets = 0;
    try { bullets = report ? JSON.parse(report.bullets).length : 0; } catch { bullets = report?.bullets.split("\n").filter(Boolean).length ?? 0; }
    const decision = await this.completion.decide({
      sessionId,
      prState: pr?.state ?? localPrState ?? "none",
      hasPushOrCommit: /\bgit\s+(?:push|commit)\b/i.test(commandText),
      hasDiff: /\bgit\s+diff\b/i.test(commandText),
      finalText,
      reportBullets: bullets,
    });
    if (decision.verdict !== "completed") return;
    eventBus.emit({ type: "taskflow.completion_detected", session_id: sessionId, pr_number: pr?.number ?? null, outcome: pr?.state ?? "unknown", decision_id: decision.decisionId, ts: Math.floor(Date.now() / 1000) });
    await runGoalMachine({ sessionId, sessions: this.deps.sessions, prs: this.deps.prs, confirm: this.deps.confirm, revisor: this.deps.revisor, mentionUserId: this.deps.mentionUserId() });
    await checkResidual({ sessionId, sessions: this.deps.sessions, store: this.deps.store, mentionUserId: this.deps.mentionUserId(), hasPendingQuestion: this.deps.hasPendingQuestion });
  }

  /** @implements CC-TF-ERROR-01 */
  private async reportFailure(sessionId: string, operation: TaskflowFailureOperation, error: unknown): Promise<void> {
    const failure = describeTaskflowFailure(error);
    log.warn({ session_id: sessionId, operation, ...taskflowFailureLogFields(failure, error) }, "taskflow operation failed");
    const ts = Math.floor(Date.now() / 1000);
    try {
      await recordTaskflowFailure(this.deps.sessions, sessionId, operation, failure, ts);
      eventBus.emit({ type: "session.event", session_id: sessionId, kind: "taskflow.failure", ts });
    } catch (recordError) {
      log.warn({ session_id: sessionId, operation, ...taskflowFailureLogFields(describeTaskflowFailure(recordError), recordError) }, "taskflow failure recording failed");
    }
    if (!await claimHumanResponseConfirmation(this.deps.sessions, sessionId)) return;
    notifyUserDecision({ kind: "question", targetSessionId: sessionId, mentionUserId: this.deps.mentionUserId(),
      text: `タスクワークフローの判定を停止しました。[${failure.code}] ${failure.message}` });
  }
}
