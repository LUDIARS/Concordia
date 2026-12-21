import { Hono } from "hono";
import type { DelegationRepo } from "../db/delegation-repo.js";
import type { PrRecordsRepo } from "../db/pr-records-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { TaskDocument, TaskStatus } from "../taskflow/types.js";
import type { TaskOverviewScan, TaskStore } from "../taskflow/store.js";
import { registerActioTaskRoutes } from "./taskflow-actio.js";
import type { TaskflowStateStore, TaskRuntimePatch } from "../taskflow/state-store.js";
import {
  buildTaskflowOverview,
  countTaskflowRows,
  resolveTaskflowSubsidiaryId,
} from "../taskflow/overview.js";
import { readSubsidiaryId } from "../shared/subsidiary-id.js";
import type { TranscriptLogsRepo } from "../db/transcript-logs-repo.js";
import { createChildLogger } from "../shared/logger.js";
import { describeTaskflowFailure } from "../taskflow/failure.js";
import { taskflowFailureLogFields } from "../taskflow/failure-diagnostics.js";
import { mainRepositoryKey } from "../taskflow/repository-identity.js";
import {
  matchesTaskflowOrganizationScope,
  parseTaskflowOrganizationScope,
  resolveTaskflowSubsidiary,
  type TaskflowSubsidiaryReference,
} from "../taskflow/subsidiary-scope.js";

const STATUSES: TaskStatus[] = ["pending", "delegated", "done", "cancelled"];
const log = createChildLogger("taskflow-api");

/** 明示 null を「消す」として通し、 未指定は変更しない。 */
function nullableStringField(
  body: Record<string, unknown> | null,
  field: "assignee" | "owner" | "source_session" | "delegation_run_id",
): Partial<TaskRuntimePatch> {
  if (!body || !(field in body)) return {};
  const value = body[field];
  if (value === null) return { [field]: null };
  return typeof value === "string" && value.trim() ? { [field]: value.trim() } : {};
}

function prNumberField(body: Record<string, unknown> | null): Partial<TaskRuntimePatch> {
  if (!body || !("pr_number" in body)) return {};
  const value = body.pr_number;
  if (value === null) return { pr_number: null };
  return typeof value === "number" && Number.isInteger(value) && value > 0 ? { pr_number: value } : {};
}

export function taskflowRouter(input: {
  store: TaskStore;
  state: TaskflowStateStore;
  sessions: SessionsRepo;
  delegation: DelegationRepo;
  prs: PrRecordsRepo;
  /** 実行状況 (最終応答・現在の tool) 用。 未指定なら該当項目は null で返す。 */
  transcripts?: Pick<TranscriptLogsRepo, "latestTailBySessions">;
  /** セッション秘密の強制検証フラグ (設定レジストリ session.enforce_session_secret、既定 false)。 */
  enforceSessionSecret?: () => boolean;
}): Hono {
  const app = new Hono();
  app.onError((error, c) => {
    const failure = describeTaskflowFailure(error);
    // Unclassified exceptions also log their type / redacted message / throw site; the response is unchanged.
    log.warn({ ...taskflowFailureLogFields(failure, error), method: c.req.method, route: c.req.routePath }, "taskflow request failed");
    c.header("Cache-Control", "no-store");
    return c.json({ error: "taskflow_actio_unavailable_or_invalid_scope", reason: failure.code }, failure.status);
  });
  app.use("*", async (c, next) => {
    c.header("Cache-Control", "no-store");
    await next();
  });
  registerActioTaskRoutes(app, input);
  app.get("/tasks", async (c) => {
    const project = c.req.query("project")?.trim().toLowerCase();
    const status = c.req.query("status")?.trim() as TaskStatus | undefined;
    if (status && !STATUSES.includes(status)) return c.json({ error: "invalid_status" }, 400);
    const scope = parseTaskflowOrganizationScope({
      subsidiaryId: c.req.query("subsidiary_id"),
      headOffice: c.req.query("head_office"),
    });
    if (!scope.ok) return c.json({ error: scope.error }, 400);
    const rawLimit = c.req.query("limit");
    const limit = rawLimit === undefined ? undefined : Number(rawLimit);
    if (limit !== undefined && (!/^\d+$/.test(rawLimit ?? "") || !Number.isSafeInteger(limit) || limit < 1)) {
      return c.json({ error: "invalid_limit" }, 400);
    }
    const row = async (document: TaskDocument) => {
      const runId = document.runtime?.delegation_run_id;
      const sessionId = document.runtime?.source_session;
      return {
        document,
        subsidiaryId: resolveTaskflowSubsidiaryId({
          run: runId ? await input.delegation.findRun(runId) : null,
          runtime: document.runtime ?? null,
          session: sessionId ? await input.sessions.findSession(sessionId) : null,
        }),
      };
    };
    const matches = ({ document, subsidiaryId }: Awaited<ReturnType<typeof row>>): boolean => {
      if (project && document.frontmatter.project.toLowerCase() !== project) return false;
      if (status && (document.runtime?.status ?? "pending") !== status) return false;
      return matchesTaskflowOrganizationScope(subsidiaryId, scope.scope);
    };
    const selection = project ? { project } : undefined;
    const documents = limit === undefined
      ? await input.store.scan(selection)
      : await input.store.scan(selection, { count: limit, matches: async (document) => matches(await row(document)) });
    const rows = (await Promise.all(documents.map(row))).filter(matches);
    const tasks = rows.slice(0, limit ?? rows.length).map(({ document, subsidiaryId }) => ({
      path: input.store.relativePath(document),
      repo_path: document.repoPath,
      title: document.title,
      ...document.frontmatter,
      ...document.runtime,
      subsidiary_id: subsidiaryId,
    }));
    return c.json({ tasks });
  });
  // runtime state の唯一の書き込み口。 md へ status を書き戻さない運用なので、
  // 状態遷移 (pending→delegated→done/cancelled) はここを通す。
  app.patch("/tasks/state", async (c) => {
    const body = await c.req.json().catch(() => null) as Record<string, unknown> | null;
    const repoPath = typeof body?.repo_path === "string" ? body.repo_path.trim() : "";
    const taskPath = typeof body?.task_path === "string" ? body.task_path.trim() : "";
    if (!repoPath || !taskPath) return c.json({ error: "repo_path and task_path are required" }, 400);
    const status = body?.status;
    if (body && "issued_by_session_id" in body) return c.json({ error: "issuing_session_is_immutable" }, 400);
    if (body && "working_session_id" in body && !input.store.setWorkingSession) return c.json({ error: "Actio task store required" }, 503);
    for (const field of ["working_session_id", "expected_working_session_id"] as const) {
      if (body && field in body && body[field] !== null && (typeof body[field] !== "string" || !(body[field] as string).trim())) {
        return c.json({ error: `invalid_${field}` }, 400);
      }
    }
    if (body && "working_session_id" in body && "source_session" in body && body.working_session_id !== body.source_session) {
      return c.json({ error: "conflicting_working_session" }, 400);
    }
    if (status !== undefined && (typeof status !== "string" || !STATUSES.includes(status as TaskStatus))) {
      return c.json({ error: "invalid_status" }, 400);
    }
    const patch: TaskRuntimePatch = {
      ...(status === undefined ? {} : { status: status as TaskStatus }),
      ...nullableStringField(body, "assignee"),
      ...nullableStringField(body, "owner"),
      ...nullableStringField(body, "source_session"),
      ...nullableStringField(body, "delegation_run_id"),
      ...prNumberField(body),
    };
    if (body && "working_session_id" in body) patch.source_session = (body.working_session_id as string | null)?.trim() ?? null;
    const key = { repoPath, taskPath };
    const current = await input.state.find(key);
    if (!current) return c.json({ error: "not_found" }, 404);
    const ownershipTouched = !!body && (
      "subsidiary_id" in body || "source_session" in body || "working_session_id" in body || "delegation_run_id" in body
    );
    if (ownershipTouched) {
      const references: TaskflowSubsidiaryReference[] = [];
      const runId = patch.delegation_run_id === undefined ? current.delegation_run_id : patch.delegation_run_id;
      if (runId) {
        const run = await input.delegation.findRun(runId);
        references.push({
          kind: "delegation_run",
          id: runId,
          found: !!run,
          subsidiaryId: run?.subsidiary_id ?? null,
        });
      }
      const sessionId = patch.source_session === undefined ? current.source_session : patch.source_session;
      if (sessionId) {
        const session = await input.sessions.findSession(sessionId);
        if (patch.source_session && session?.status === "ended") return c.json({ error: "working_session_ended" }, 409);
        if (patch.source_session && session && await mainRepositoryKey(session.repo_path) !== await mainRepositoryKey(repoPath)) {
          return c.json({ error: "working_session_repository_mismatch" }, 409);
        }
        references.push({
          kind: "source_session",
          id: sessionId,
          found: !!session,
          subsidiaryId: readSubsidiaryId(session?.metadata ?? null),
        });
      }
      const ownership = resolveTaskflowSubsidiary({
        explicit: body && "subsidiary_id" in body ? body.subsidiary_id : undefined,
        references,
      });
      if (!ownership.ok) {
        const statusCode = ownership.error === "conflicting_subsidiary_ownership" ? 409 : 400;
        return c.json({ error: ownership.error }, statusCode);
      }
      if (ownership.subsidiaryId !== undefined) patch.subsidiary_id = ownership.subsidiaryId;
    }
    if (input.store.updateStatus) {
      if (patch.subsidiary_id !== undefined && patch.subsidiary_id !== current.subsidiary_id) {
        return c.json({ error: "Actio task ownership cannot be changed through execution state" }, 409);
      }
      // Verify remote ownership even for association-only updates. Actio status
      // commits first; if local persistence fails, retry the same status/id.
      await input.store.read?.(repoPath, taskPath, current.subsidiary_id);
      if (patch.status) await input.store.updateStatus(repoPath, taskPath, patch.status, current.subsidiary_id);
    }
    if (patch.source_session !== undefined && input.store.setWorkingSession) {
      await input.store.setWorkingSession(repoPath, taskPath, patch.source_session, current.subsidiary_id,
        body?.expected_working_session_id as string | null | undefined);
    }
    if (!await input.state.update(key, patch)) {
      return c.json({ error: "no_changes" }, 404);
    }
    return c.json({ ok: true, state: await input.state.find(key) });
  });
  app.get("/overview", async (c) => {
    const project = c.req.query("project")?.trim().toLowerCase();
    const status = c.req.query("status")?.trim() as TaskStatus | undefined;
    const teamId = c.req.query("team_id")?.trim();
    if (status && !STATUSES.includes(status)) return c.json({ error: "invalid_status" }, 400);
    const scope = parseTaskflowOrganizationScope({
      subsidiaryId: c.req.query("subsidiary_id"),
      headOffice: c.req.query("head_office"),
    });
    if (!scope.ok) return c.json({ error: scope.error }, 400);
    const selection = project ? { project } : undefined;
    const scan: TaskOverviewScan = input.store.scanForOverview
      ? await input.store.scanForOverview(selection)
      : { documents: await input.store.scan(selection) };
    const overview = await buildTaskflowOverview({
      documents: scan.documents,
      relativePath: (document) => input.store.relativePath(document),
      sessions: await input.sessions.listSessions({}),
      runs: await input.delegation.recentRuns(1000),
      prs: await input.prs.list({ limit: 500 }),
      loadTails: input.transcripts
        ? (sessionIds) => input.transcripts!.latestTailBySessions(sessionIds)
        : undefined,
    });
    const tasks = overview.tasks.filter((task) => {
      if (project && task.project.toLowerCase() !== project) return false;
      if (teamId && task.team_id !== teamId) return false;
      if (!matchesTaskflowOrganizationScope(task.subsidiary_id, scope.scope)) return false;
      return !status || task.status === status;
    });
    return c.json({
      ...overview,
      counts: countTaskflowRows(tasks),
      tasks,
      ...(scan.partialReason ? { partial_reason: scan.partialReason } : {}),
      ...scan.freshness,
    });
  });
  return app;
}
