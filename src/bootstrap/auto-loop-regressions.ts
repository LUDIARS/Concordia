import type { DelegationRepo, DelegationRunRow } from "../db/delegation-repo.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DelegationService } from "../delegation/service.js";
import type { RevisorClient, RevisorLocalPr } from "../pr/revisor-client.js";
import { normalizeRepoOrigin } from "../pr/normalize.js";
import type { ActioTaskStore } from "../taskflow/actio-store.js";
import { repositoryKey, type ActioBinding } from "../taskflow/actio-binding.js";
import { autoLoopBusinessDate } from "../auto-loop/policy.js";
import { isRegressionMerge, regressionDayStart } from "../auto-loop/regression-policy.js";
import { readMergedRegression, verifyMergedRegressionRemoval } from "../auto-loop/regression-artifact.js";
import { RegressionMaintenance, type RegressionPr } from "../auto-loop/regression-maintenance.js";
import { ASSERTION_FAILURE, regressionPrompt } from "../auto-loop/regression-prompt.js";
import type { AutoLoopRepository } from "../auto-loop/repository.js";
import type { LoopCapacity, RegressionSource } from "../auto-loop/regression-repository.js";
import type { Awaitable } from "../shared/awaitable.js";

const MAINTENANCE_TRIGGER = "auto-loop-regression:";

export type AutoLoopRegressionDeps = {
  projects: Pick<ProjectCodesRepo, "findByCode" | "findByRepoOrigin">;
  tasks: Pick<ActioTaskStore, "create">;
  delegation: Pick<DelegationService, "invoke" | "invokeDefinition">;
  runs: Pick<DelegationRepo, "findRun" | "findRunByChildSession">;
  sessions: Pick<SessionsRepo, "findSession">;
  revisor: Pick<RevisorClient, "getLocalPrDetail" | "findLocalPrByBranch" | "listMergedLocalPrFactsSince">;
  submittedPrId(sessionId: string, branch: string): Awaitable<string | null>;
  linkedBindings(): Promise<readonly ActioBinding[]>;
  warn(context: string, error: unknown): void;
};

export function createRegressionMaintenance(deps: AutoLoopRegressionDeps, repository: AutoLoopRepository,
  capacity: () => LoopCapacity | Promise<LoopCapacity>, retention: () => { days: number; runs: number }): RegressionMaintenance {
  const readPr = async (run: DelegationRunRow, origin: string): Promise<RegressionPr | null> => {
    if (!run.child_session_id || !run.spawn_branch) return null;
    const id = await deps.submittedPrId(run.child_session_id, run.spawn_branch);
    const pr = id ? await deps.revisor.getLocalPrDetail(id) : await deps.revisor.findLocalPrByBranch(origin, run.spawn_branch);
    return matchPr(pr, origin, run.spawn_branch, run.child_session_id);
  };
  return new RegressionMaintenance({
    repository, capacity, retention, now: Date.now, warn: deps.warn,
    async sources(day) {
      const [bindings, prs] = await Promise.all([
        deps.linkedBindings(), deps.revisor.listMergedLocalPrFactsSince(regressionDayStart(day), true),
      ]);
      const paths = new Set(bindings.map(binding => repositoryKey(binding.repoPath)));
      const batches = new Map<string, RegressionSource>();
      const seen = new Set<string>();
      for (const pr of prs) {
        const project = deps.projects.findByRepoOrigin(pr.repository);
        if (!project?.repo_origin || !paths.has(repositoryKey(project.repo_path))
          || !pr.mergeCommitSha || !/^[a-f0-9]{40,64}$/.test(pr.mergeCommitSha) || seen.has(pr.id)) continue;
        const run = pr.sessionId ? await deps.runs.findRunByChildSession(pr.sessionId) : null;
        const trigger = run?.triggered_by ?? "";
        if (!isRegressionMerge({ status: pr.status, mergedAt: Date.parse(pr.updatedAt),
          regressionJob: trigger.startsWith(MAINTENANCE_TRIGGER) || await repository.regressions.isMaintenancePr(pr.id) }, day)) continue;
        seen.add(pr.id);
        const reference = trigger.startsWith("auto-loop:actio:") ? trigger.slice("auto-loop:".length) : null;
        const original = reference ? await repository.task(reference) : null;
        let batch = batches.get(project.code);
        if (!batch) {
          batch = { sourceDay: day, project: project.code, repoPath: project.repo_path, origin: project.repo_origin, merges: [] };
          batches.set(project.code, batch);
        }
        batch.merges.push({ id: pr.id, title: pr.title, revision: pr.mergeCommitSha,
          reference, category: original?.category ?? null, teamId: run?.team_id ?? null });
      }
      return [...batches.values()];
    },
    async attempt(job, regression) {
      const run = await deps.runs.findRun(job.runId);
      if (!run) return null;
      const ended = !!run.child_session_id && (await deps.sessions.findSession(run.child_session_id))?.status === "ended";
      const terminal = run.status === "completed" || run.status === "failed" || run.status === "spawn_failed" || ended;
      if (!terminal) return { status: "active", pr: null };
      if (job.stage !== "run") return { status: "unknown", pr: await readPr(run, regression.origin) };
      if (!run.finished_at || autoLoopBusinessDate(run.finished_at) !== job.day) return { status: "unknown", pr: null };
      if (run.status === "completed") return { status: "passed", pr: null };
      const marker = run.error?.split(/\r?\n/, 1)[0]?.trim();
      return { status: run.status === "failed" && marker === ASSERTION_FAILURE ? "failed" : "unknown", pr: null };
    },
    readArtifact: readMergedRegression,
    verifyRemoval: verifyMergedRegressionRemoval,
    async dispatch(job, subject) {
      const project = deps.projects.findByCode(subject.project);
      if (!project?.repo_origin || repositoryKey(project.repo_path) !== repositoryKey(subject.repoPath)
        || normalizeRepoOrigin(project.repo_origin).toLowerCase() !== normalizeRepoOrigin(subject.origin).toLowerCase()) return false;
      const input = {
        cwd: subject.repoPath, project: subject.repoPath, spawn: true, worktree: true,
        reserved_run_id: job.runId, triggered_by: `${MAINTENANCE_TRIGGER}${job.key}`,
        scheduled_run_queue: true, task_binding: "caller" as const,
        args: { target_repo: subject.repoPath, task: regressionPrompt(job, subject) },
      };
      const result = job.stage === "run"
        ? await deps.delegation.invokeDefinition({
          template_id: null, call_name: "auto-loop-regression-test", title: "期限付き回帰テストの日次実行",
          category: "parttimer", target_provider: "codex", model: "sol", default_cwd: null,
          prompt_template: "${task}", input_schema: JSON.stringify([
            { name: "task", type: "string", required: true },
          ]),
        }, input)
        : await deps.delegation.invoke({ ...input, call_name: "sol" });
      return result.ok;
    },
    async issue(row) {
      const teams = new Set(row.merges.map(merge => merge.teamId).filter((id): id is string => !!id));
      const sources = row.merges.map(merge => [merge.id, merge.reference].filter(Boolean).join(" "));
      const task = await deps.tasks.create({
        repoPath: row.repoPath, subsidiaryId: null, teamId: teams.size === 1 ? [...teams][0] : null,
        sourceRef: `${MAINTENANCE_TRIGGER}${row.id}:issue`,
        title: `期限付き回帰テストの失敗 (${row.reference})`, kind: "不具合", memoryLinks: [],
        body: `マージ業務日 ${row.sourceDay}\nRevisor local PR と元の仕事\n${sources.join("\n")}\n検出業務日 ${row.issueDay}\n`
          + `対象テスト ${row.artifact?.paths.join(", ")}\nオートループ回帰台帳 ID ${row.id}`,
      });
      return task.path;
    },
  });
}

function matchPr(pr: RevisorLocalPr | null, origin: string, branch: string, sessionId: string): RegressionPr | null {
  if (!pr || normalizeRepoOrigin(pr.repository).toLowerCase() !== normalizeRepoOrigin(origin).toLowerCase()
    || pr.headRef !== branch || (pr.sessionId && pr.sessionId !== sessionId)) return null;
  return { id: pr.id, status: pr.status, revision: pr.mergeCommitSha ?? null, updatedAt: Date.parse(pr.updatedAt) };
}
