import type { DbQueryable } from "../db/port/types.js";
import type { SettingsStore } from "../admin/settings-store.js";
import type { DelegationRepo } from "../db/delegation-repo.js";
import type { DiscordPendingQuestionsRepo } from "../db/discord-repo.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { TranscriptLogsRepo } from "../db/transcript-logs-repo.js";
import type { DelegationService } from "../delegation/service.js";
import type { DelegationQueue } from "../delegation/queue.js";
import type { ResearchTools } from "../developer-tools/research.js";
import type { ActioTaskStore } from "../taskflow/actio-store.js";
import type { TaskDocument } from "../taskflow/types.js";
import type { ActioBindingReader } from "../taskflow/actio-binding-scope.js";
import { repositoryKey } from "../taskflow/actio-binding.js";
import { runClaude } from "../rules/claude-runner.js";
import { createInspector } from "../auto-loop/inspection.js";
import { gitInspectionSource } from "../auto-loop/inspection-git.js";
import { DEFAULT_AUTO_LOOP_LIMIT, type Candidate } from "../auto-loop/policy.js";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { startAutoLoopScheduler } from "../auto-loop/scheduler.js";
import { AutoLoopTick } from "../auto-loop/tick.js";
import { DEFAULT_REGRESSION_DAYS, DEFAULT_REGRESSION_RUNS } from "../auto-loop/regression-policy.js";
import { autoLoopLimit } from "../auto-loop/stampede-policy.js";
import { AUTO_LOOP_QUESTION_OWNER } from "../auto-loop/human-gate.js";
import { createAutoLoopStatus } from "../auto-loop/status.js";
import { StampedeConfirmation, type AppendTaskNote } from "../auto-loop/stampede-confirmation.js";
import { StampedeCutoff } from "../auto-loop/stampede-cutoff.js";
import { createStampedePreflightInspector } from "../auto-loop/stampede-preflight-inspection.js";
import { createAutoLoopStallObserver } from "./auto-loop-stall-observer.js";
import { createRegressionMaintenance, type AutoLoopRegressionDeps } from "./auto-loop-regressions.js";
import { personalContractLaunchRefusal } from "../personal-contract/launch-origin.js";
import { autoLoopEffectiveState, type AutoLoopBudgetState, type AutoLoopEffectiveState } from "../auto-loop/effective-state.js";
import type { Awaitable } from "../shared/awaitable.js";

function candidate(project: string, task: TaskDocument): Candidate {
  return {
    project, reference: task.path, title: task.title, repoPath: task.repoPath, status: task.runtime?.status ?? "",
    priority: typeof task.frontmatter.priority === "string" ? task.frontmatter.priority : null,
    createdAt: String(task.frontmatter.created_at ?? task.frontmatter.created),
    category: typeof task.frontmatter.category === "string" ? task.frontmatter.category : null,
    assigned: !!(task.frontmatter.working_session_id || task.runtime?.source_session || task.runtime?.delegation_run_id),
  };
}

export function createAutoLoopRuntime(deps: {
  db: DbQueryable;
  settings: Pick<SettingsStore, "get">;
  projects: Pick<ProjectCodesRepo, "findByCode" | "findByRepoOrigin" | "list">;
  bindings: ActioBindingReader;
  listCategories(): Promise<string[]>;
  tasks: Pick<ActioTaskStore, "listForAutoLoop" | "read" | "appendTaskNote" | "create">;
  questions: DiscordPendingQuestionsRepo;
  delegation: Pick<DelegationService, "invoke" | "invokeDefinition">;
  runs: Pick<DelegationRepo, "findRun" | "findRunByChildSession">;
  sessions: Parameters<typeof createAutoLoopStallObserver>[0]["sessions"];
  transcriptLogs: Pick<TranscriptLogsRepo, "listBySession" | "tsSpan">;
  endSession(sessionId: string): Promise<void>;
  submittedPr(sessionId: string, branch: string): Awaitable<string | null>;
  submittedPrId: AutoLoopRegressionDeps["submittedPrId"];
  revisor: AutoLoopRegressionDeps["revisor"];
  queue: Pick<DelegationQueue, "activeCount" | "maxConcurrency" | "queuedCount">;
  research: ResearchTools;
  /**
   * 組織キーで巡回するとき入る「Cc 自身」の枠と本社・組織の段で、 いま起動を始められるか (spec/feature/org-key-budget.md §12 の D9)。
   * 画面に実効値と理由を出すためだけに使う。 未注入なら「確かめられない」として扱う。
   */
  budgetState?(): Promise<AutoLoopBudgetState>;
  warn(context: string, error: unknown): void;
}) {
  const repository = new AutoLoopRepository(deps.db);
  const limit = async () => {
    const raw = Number(deps.settings.get("auto_loop.max_concurrency"));
    return autoLoopLimit(await repository.stampede(), Number.isSafeInteger(raw) && raw > 0 ? raw : DEFAULT_AUTO_LOOP_LIMIT);
  };
  const linkedBindings = async () => (await deps.bindings()).filter(binding => binding.subsidiaryId === null);
  const linkedProjects = async () => {
    const paths = new Set((await linkedBindings()).map(binding => repositoryKey(binding.repoPath)));
    return deps.projects.list().filter(project => paths.has(repositoryKey(project.repo_path)));
  };
  const status = createAutoLoopStatus({
    repository, limit, projects: () => deps.projects.list(), listCategories: deps.listCategories,
    async listTasks() {
      const projects = await linkedProjects();
      const tasks: Candidate[] = [];
      const batchSize = 4;
      for (let i = 0; i < projects.length; i += batchSize) {
        const pages = await Promise.all(projects.slice(i, i + batchSize).map(async project =>
          (await deps.tasks.listForAutoLoop(project.repo_path)).map(task => ({ ...task, project: project.code }))));
        tasks.push(...pages.flat());
      }
      return tasks;
    },
    now: Date.now, warn: deps.warn,
  });
  const judge = async (prompt: string): Promise<string> => {
    const result = await runClaude(prompt, { conversationOnly: true, recordPrompt: false, model: "sonnet", timeoutMs: 45_000 });
    if (!result.ok) throw new Error("auto-loop inspection judgment failed");
    return result.stdout;
  };
  const inspect = createInspector({
    research: deps.research,
    source: gitInspectionSource,
    origin: (code) => deps.projects.findByCode(code)?.repo_origin ?? null,
    judge,
  });
  const read = async (item: Candidate) => {
    const task = await deps.tasks.read(item.repoPath, item.reference, null);
    const current = candidate(item.project, task);
    return { ...current, body: task.body, assigned: current.assigned ?? false };
  };
  const createQuestion = async (task: Candidate, requestId: string, details: string): Promise<number> =>
    ((await deps.questions.findByProviderRequest(AUTO_LOOP_QUESTION_OWNER, requestId)) ?? (await deps.questions.insert({
      session_id: AUTO_LOOP_QUESTION_OWNER, providerRequestId: requestId,
      question: `オートループ [${task.project}] ${task.title.slice(0, 250)} (${task.reference})\n${details}`,
      options: [],
    }))).id;
  const decision = async (row: { questionId: number | null }) => {
    const question = row.questionId === null ? null : await deps.questions.findById(row.questionId);
    return question?.session_id === AUTO_LOOP_QUESTION_OWNER && question.answered_at !== null && question.answer_text
      ? { text: question.answer_text, at: question.answered_at * 1000 } : null;
  };
  const appendNote: AppendTaskNote = async (item, note, ownsWork, version) => {
    const project = deps.projects.findByCode(item.project);
    if (!project) throw new Error("auto-loop project binding unavailable");
    return deps.tasks.appendTaskNote(project.repo_path, item.reference, note, ownsWork, version);
  };
  const confirmation = new StampedeConfirmation({
    repository, read, createQuestion, decision, appendNote,
    inspect: createStampedePreflightInspector(judge), now: Date.now, warn: deps.warn,
  });
  const cutoff = new StampedeCutoff({
    repository, ...createAutoLoopStallObserver(deps), appendNote, now: Date.now, warn: deps.warn,
  });
  const capacity = async () => {
    const [active, queued] = await Promise.all([deps.queue.activeCount(), deps.queue.queuedCount()]);
    return { limit: await limit(), globalLimit: deps.queue.maxConcurrency(), globalUsed: active + queued };
  };
  const retentionValue = (key: string, fallback: number) => {
    const value = Number(deps.settings.get(key));
    return Number.isSafeInteger(value) && value > 0 && value <= 365 ? value : fallback;
  };
  const regressions = createRegressionMaintenance({ ...deps, linkedBindings }, repository, capacity, () => ({
    days: retentionValue("auto_loop.regression_max_days", DEFAULT_REGRESSION_DAYS),
    runs: retentionValue("auto_loop.regression_max_runs", DEFAULT_REGRESSION_RUNS),
  }));
  const tick = new AutoLoopTick({
    repository, confirmation, cutoff,
    linkedProjects: async () => (await linkedProjects()).map(project => project.code),
    async list(code) {
      const project = deps.projects.findByCode(code);
      if (!project) return [];
      return (await deps.tasks.listForAutoLoop(project.repo_path))
        .filter(task => task.status === "pending").map(task => ({ ...task, project: code }));
    },
    read, inspect, createQuestion, answer: async row => (await decision(row))?.text ?? null,
    async invoke(task, runId, answer, version) {
      const result = await deps.delegation.invoke({
        call_name: "sol", cwd: task.repoPath, project: task.repoPath, spawn: true, worktree: true,
        reserved_run_id: runId, pending_task_queue: true, expected_task_revision: version, origin: "self-automation", triggered_by: `auto-loop:${task.reference}`,
        args: { target_repo: task.repoPath, taskflow_reference: task.reference, task: "Actio の参照を取得して合意済みの範囲を実装する。" },
        extra_prompt: [
          "オートループによる依頼です。変更と Revisor local PR 提出まで進めてください。",
          "この依頼にテスト実行、サービス操作、マージの許可は含まれません。人間の明示許可を確認してください。",
          ...(answer ? [`着手前点検に対する人間の回答\n${answer}`] : []),
        ].join("\n"),
      });
      return result.ok ? { ok: true } : { ok: false, error: "既存の委託経路が受付を拒否しました。委託と Actio の状態を確認してください。" };
    },
    async runOutcome(runId) {
      const run = await deps.runs.findRun(runId);
      if (!run) return null;
      const submitted = run.child_session_id && run.spawn_branch
        ? await deps.submittedPr(run.child_session_id, run.spawn_branch) : null;
      if (run.status === "completed") return { phase: "completed", detail: submitted ?? `委託完了 ${runId}` };
      if (run.status === "failed" || run.status === "spawn_failed"
        || (run.child_session_id && (await deps.sessions.findSession(run.child_session_id))?.status === "ended")) {
        return { phase: "failed", detail: submitted ? `委託失敗。提出済み PR ${submitted}` : `委託が完了を報告せず終了 ${runId}` };
      }
      if (submitted) return { phase: "pr_submitted", detail: submitted };
      return { phase: "delegated", detail: `委託キュー受付 ${runId}` };
    },
    capacity,
    maintainRegressions: (ownsWork) => regressions.run(ownsWork),
    now: Date.now,
    warn: deps.warn,
  });
  let schedulerRunning = false;
  /** いま本当に巡回しているかと、 止まっている理由 (画面・API が保存値と並べて出す)。 */
  const effective = async (): Promise<AutoLoopEffectiveState> => {
    let budget: AutoLoopBudgetState = { kind: "unavailable" };
    if (deps.budgetState) {
      try {
        budget = await deps.budgetState();
      } catch (error) {
        deps.warn("budget-state", error);
      }
    }
    return autoLoopEffectiveState({
      schedulerRunning, personalContractRefusal: personalContractLaunchRefusal("self-automation"), budget,
    });
  };
  return { repository, status, effective, start: () => {
    // オートループ (スタンピード・承認待ちなしの委託を含む) は共有バックログを無人で消化する (self-automation)。
    // 個人契約では動かさない。別アカウントで起動する経路ができるまで巡回を始めない
    // (spec/feature/personal-contract-auto-stop.md)。
    const refusal = personalContractLaunchRefusal("self-automation");
    if (refusal) {
      deps.warn("personal-contract-stopped", new Error(refusal));
      return { async stop() { /* 巡回を始めていない */ } };
    }
    const scheduler = startAutoLoopScheduler(tick, (error) => deps.warn("tick", error));
    schedulerRunning = true;
    return { async stop() {
      schedulerRunning = false;
      await scheduler.stop();
    } };
  } };
}
