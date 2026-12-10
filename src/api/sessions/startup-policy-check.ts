// @spec 初期ポリシーの版と照合
import type { Hono } from "hono";
import { z } from "zod";
import type { SessionsApiDeps } from "./deps.js";
import type { SessionRow } from "../../shared/types.js";
import { eventBus } from "../../events.js";
import { buildStartupPolicy, readStartupPolicy, startupPolicyDelta, STARTUP_POLICY_KEY, type StartupPolicySnapshot } from "../../control/startup-policy.js";
import { SESSION_WORK_POLICY_SOURCE } from "../../control/session-work-policy.js";
import { selectStartupPolicyProject } from "../../control/startup-policy-project.js";
import { createChildLogger } from "../../shared/logger.js";
import { repositorySearchGuidance, type RepositorySearchGuidance } from "../../control/repo-search-capabilities.js";
import { isWorkspaceRootCwd } from "../../control/session-work-policy.js";
import { createProjectResolver } from "../../projects/project-resolver.js";
import { contextEvidenceKey, hasConfirmedContextPresence } from "../../control/inject-context-presence.js";
import { resolveMajorInjectText } from "../../control/major-inject-resolver.js";
import { selectContextScope } from "../../control/inject-context-scope.js";
import { deliverProjectRules } from "../../control/project-rules-delivery.js";

export type PolicyDeps = Pick<SessionsApiDeps, "repo" | "projectCodes" | "resolveProjectStartupWorkflow" | "resolveWorkspaceRoots" | "majorInject" | "resolveContextLinks" | "departmentStartupInject" | "openBountyEvents"> & {
  /** Upper bound for observing the Cc host's search tools. Tests under heavy load pass a longer bound. */
  searchObservationTimeoutMs?: number;
  /** Reader of the Cc host's search tools. Defaults to the process-wide reader, whose in-flight slots are shared. */
  searchGuidance?: RepositorySearchGuidance;
};
const DEFAULT_SEARCH_OBSERVATION_TIMEOUT_MS = 5_500;
const log = createChildLogger("startup-policy");
const samePath = (a: string, b: string) => a.replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase() === b.replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();

export async function resolveStartupPolicy(deps: PolicyDeps, session: Pick<SessionRow, "repo_path" | "repo_origin" | "branch" | "provider"> & Partial<Pick<SessionRow, "target_project" | "metadata">>, requestedBranch: string | null = null, includeSearch = true): ReturnType<typeof buildStartupPolicy> {
  const projects = deps.projectCodes?.list() ?? [];
  const roots = deps.resolveWorkspaceRoots?.() ?? [];
  const project = selectStartupPolicyProject(projects, session, roots);
  const confirmedRepo = project && !isWorkspaceRootCwd(session.repo_path, roots)
    && createProjectResolver(projects).codeForRepo(session.repo_path) === project.code;
  const contextPresence = !!(confirmedRepo && hasConfirmedContextPresence({ ...session, metadata: session.metadata ?? null }, project.code));
  const links = contextPresence && deps.resolveContextLinks
    ? await deps.resolveContextLinks(session.repo_path, session.repo_origin).catch(() => ({ praeforma: "", anatomia: "" }))
    : { praeforma: "", anatomia: "" };
  const scope = selectContextScope(contextPresence, project ? project.ddd_enabled === 1 : null, links);
  const searchCapabilitiesText = includeSearch && confirmedRepo
    ? await boundedSearchGuidance(deps.searchGuidance ?? repositorySearchGuidance, session.repo_path, session.provider, deps.searchObservationTimeoutMs ?? DEFAULT_SEARCH_OBSERVATION_TIMEOUT_MS).catch(() => "[Cc search environment] 確定済みリポジトリのCcホスト観測を取得できませんでした。作業先端末で検索手段を確認してください。")
    : "";
  return buildStartupPolicy({ repoPath: session.repo_path, repoOrigin: session.repo_origin, observedBranch: session.branch,
    provider: session.provider, pendingSpawn: requestedBranch ? { branch: requestedBranch, project: null } : null,
    workspaceRoots: roots, projectRoot: project?.repo_path, projectCode: project?.code,
    requirements: project ? { ddd: !!project.ddd_enabled, tests: !!project.tests_required,
      ontime: !!project.ontime_tests_required, workContract: !!project.contract_enabled } : null,
    searchCapabilitiesText, majorInject: deps.majorInject, contextPresence, contextDdd: scope.ddd,
    openBountyEvents: (await deps.openBountyEvents?.()) ?? [],
    praeformaContext: scope.praeforma ? resolveMajorInjectText("session.context.praeforma", deps.majorInject, { url: scope.praeforma }) : "",
    anatomiaContext: scope.anatomia ? resolveMajorInjectText("session.context.anatomia", deps.majorInject, { url: scope.anatomia }) : "" });
}

async function boundedSearchGuidance(guidance: RepositorySearchGuidance, root: string, provider: string, timeoutMs: number): Promise<string> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  try {
    return await Promise.race([
      guidance(root, provider),
      new Promise<never>((_resolve, reject) => { timer = setTimeout(() => reject(new Error("search observation timed out")), timeoutMs); }),
    ]);
  } finally { if (timer) clearTimeout(timer); }
}

/** Registration and hook checks share one resolver; hook observations never rebind a session. */
type RefreshResult = { revision: string | null; changed: boolean; delivery: "unconfirmed"; stale?: boolean };

/**
 * 同じセッションへの点検が重なったら、走っている点検の結果を共有する。
 * 読み出しと書き込みの間に DB の await が挟まるので、並べて走らせると両方が古い基準で差分を送ってしまう。
 */
const inFlightRefresh = new Map<string, Promise<RefreshResult>>();

export function refreshStartupPolicy(deps: PolicyDeps, id: string): Promise<RefreshResult> {
  const running = inFlightRefresh.get(id);
  if (running) return running;
  const started = runStartupPolicyRefresh(deps, id).finally(() => {
    if (inFlightRefresh.get(id) === started) inFlightRefresh.delete(id);
  });
  inFlightRefresh.set(id, started);
  return started;
}

async function runStartupPolicyRefresh(deps: PolicyDeps, id: string): Promise<RefreshResult> {
  const session = await deps.repo.findSession(id);
  if (!session) return { revision: null, changed: false, delivery: "unconfirmed" };
  const baseline = readStartupPolicy(session.metadata);
  // 起動時の注入を「初期だけ」にした部署は、 作業ポリシーの更新もプロジェクト規則も送らない (departments.md §9.5)。
  if (session.department_id && (await deps.departmentStartupInject?.(session.department_id)) === "initial-only") {
    return { revision: baseline?.revision ?? null, changed: false, delivery: "unconfirmed" };
  }
  const { policy } = await resolveStartupPolicy(deps, session, baseline?.fields.requestedBranch || null);
  const current = await deps.repo.findSession(id);
  if (!current || current.repo_path !== session.repo_path || current.branch !== session.branch
    || current.repo_origin !== session.repo_origin || current.target_project !== session.target_project
    || current.provider !== session.provider
    || contextEvidenceKey(current.metadata) !== contextEvidenceKey(session.metadata)
    || readStartupPolicy(current.metadata)?.revision !== baseline?.revision
    || readStartupPolicy(current.metadata)?.delivery !== baseline?.delivery) {
    return { revision: readStartupPolicy(current?.metadata ?? null)?.revision ?? null, changed: false, delivery: "unconfirmed", stale: true };
  }
  // 初回案内がまだ遅延配送前なら、別に全文を送らず予約中の案内を最新版へ差し替える。
  // 配送は deliverScheduledStartupPolicy が 1 回だけ行い、プロジェクト規則もその後に届ける。
  if (baseline?.delivery === "scheduled") {
    if (baseline.revision !== policy.revision) {
      await deps.repo.updateMetadata(id, (metadata) => ({ ...metadata, [STARTUP_POLICY_KEY]: { ...policy, delivery: "scheduled" } }));
    }
    return { revision: policy.revision, changed: baseline.revision !== policy.revision, delivery: "unconfirmed" };
  }
  const text = startupPolicyDelta(baseline, policy);
  if (text) {
    const ts = Math.floor(Date.now() / 1000);
    await deps.repo.appendEvent({ session_id: id, ts, kind: "inject", payload: { source: SESSION_WORK_POLICY_SOURCE, text, revision: policy.revision } });
    await deps.repo.updateMetadata(id, (metadata) => ({ ...metadata, [STARTUP_POLICY_KEY]: policy }));
    eventBus.emit({ type: "session.inject", target_session_id: id, text, source: SESSION_WORK_POLICY_SOURCE, ts });
  }
  // 登録が確定したプロジェクト (と触った別リポのプロジェクト) の実装ポリシー / ルール本文を届ける。
  // 起動案内の後に送るので、案内の資料パスとルール本文の順序が入れ替わらない。
  await deliverProjectRules({
    repo: deps.repo,
    projects: () => deps.projectCodes?.list() ?? [],
    workspaceRoots: () => deps.resolveWorkspaceRoots?.() ?? [],
  }, id).catch((err) => log.warn({ err, session_id: id }, "project rules delivery failed"));
  return { revision: policy.revision, changed: !!text, delivery: "unconfirmed" };
}

/**
 * 予約中の初回案内を 1 回だけ配送する。登録後に差し替えられていれば最新版を送る。
 * 既に配送済み (queued) なら何もしない。配送した本文を返す。
 */
export async function deliverScheduledStartupPolicy(deps: PolicyDeps, id: string, loggedRevision: string | null): Promise<string | null> {
  let delivered: StartupPolicySnapshot | null = null;
  await deps.repo.updateMetadata(id, (metadata) => {
    const current = readStartupPolicy(JSON.stringify(metadata));
    if (current?.delivery !== "scheduled") return metadata;
    delivered = current;
    return { ...metadata, [STARTUP_POLICY_KEY]: { ...current, delivery: "queued" } };
  });
  const policy = delivered as StartupPolicySnapshot | null;
  if (!policy) return null;
  const ts = Math.floor(Date.now() / 1000);
  // 登録時に記録した版と違う版を送るときだけ、実際に送った本文を記録する。
  if (policy.revision !== loggedRevision) {
    await deps.repo.appendEvent({ session_id: id, ts, kind: "inject", payload: { source: SESSION_WORK_POLICY_SOURCE, text: policy.text, revision: policy.revision } });
  }
  eventBus.emit({ type: "session.inject", target_session_id: id, text: policy.text, source: SESSION_WORK_POLICY_SOURCE, ts });
  await deliverProjectRules({
    repo: deps.repo,
    projects: () => deps.projectCodes?.list() ?? [],
    workspaceRoots: () => deps.resolveWorkspaceRoots?.() ?? [],
  }, id).catch((err) => log.warn({ err, session_id: id }, "project rules delivery failed"));
  return policy.text;
}

/** Binding remains responsive while registry lookup and resource discovery run. */
export function requestStartupPolicyRefresh(deps: PolicyDeps, id: string): void {
  void refreshStartupPolicy(deps, id).catch((err) => log.warn({ err }, "startup policy refresh failed"));
}

export function registerStartupPolicyCheck(app: Hono, deps: PolicyDeps): void {
  app.post("/:id/startup-policy-check", async (c) => {
    const session = await deps.repo.findSession(c.req.param("id"));
    if (!session || session.status !== "active") return c.json({ ok: false, reason: "active_session_required" }, 404);
    const parsed = z.object({ cwd: z.string().min(1).max(4096), branch: z.string().max(256).nullable(),
      provider: z.string().max(80) }).strict().safeParse(await c.req.json().catch(() => null));
    if (!parsed.success) return c.json({ ok: false, reason: "invalid_observation" }, 400);
    const observed = parsed.data;
    if (!samePath(observed.cwd, session.repo_path) || observed.branch !== session.branch || observed.provider !== session.provider) {
      return c.json({ ok: false, reason: "binding_mismatch", context: "[Cc policy] 実cwd・branch・providerとCc登録が一致しません。対象を照合して登録を直してください。このフックは登録を上書きしていません。" });
    }
    return c.json({ ok: true, ...await refreshStartupPolicy(deps, session.id) });
  });
}
