/**
 * /v1/owner-entry — Concordia 本人のウィジェット入口 API。
 *
 * - 全口 loopback 直接接続のみ・Cache-Control: no-store・x-concordia-widget-caller 必須 (CC-UL-INV-13)。
 * - 全 POST は加えて x-concordia-owner-device (有効な端末の鍵) 必須 (CC-UL-INV-11)。
 * - 全 POST は request_id (UUID) ごとに owner_entry_receipts でべき等実行する (CC-UL-INV-12)。
 * - GET  /v1/owner-entry/options        選択肢 (プロジェクト・active な持ち主本人のセッション・司令塔)
 * - POST /v1/owner-entry/tasks          Actio タスク作成 + 実装種類なら owner-task 提案作成
 * - POST /v1/owner-entry/instructions   提案作成 (または task_reference の既存提案) → 単一口 ProposalLaunchPort で起動
 *                                       (券 widget-instruction / 証拠 widget-caller+owner-device / metadata owner_entry="widget")
 * - POST /v1/owner-entry/session-inputs active な持ち主本人のセッションへの追加指示 (inject 出所 owner-widget)
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { Hono, type Context } from "hono";
import { z } from "zod";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import {
  DEFAULT_LAUNCH_STAGES,
  InvalidLaunchProposalInputError,
  LAUNCH_PROPOSAL_UNAVAILABLE_ERROR,
  LaunchProposalNotFoundError,
  LaunchProposalStateConflictError,
  LaunchProposalUnavailableError,
  validateCommander,
  validateStages,
  type LaunchCommander,
  type LaunchStage,
} from "../launch-proposals/proposal-domain.js";
import type { LaunchProposalsService } from "../launch-proposals/service.js";
import {
  OWNER_DEVICE_KEY_HEADER,
  OWNER_DEVICE_KEY_UNAVAILABLE_ERROR,
  OwnerDeviceKeyUnavailableError,
} from "../owner-widget-entry/device-key-domain.js";
import type { OwnerDeviceKeysService } from "../owner-widget-entry/device-key-service.js";
import {
  OWNER_ENTRY_COMMANDERS,
  OWNER_ENTRY_WIDGET,
  deriveInstructionTitle,
  isImplementationTaskKind,
  resolveProjectCodeRow,
  selectOwnerEntrySessionOptions,
  validateOwnerEntrySessionTarget,
} from "../owner-widget-entry/owner-entry-policy.js";
import {
  OwnerEntryReceiptsUnavailableError,
  type OwnerEntryReceiptsStore,
} from "../owner-widget-entry/receipts-repo.js";
import {
  OWNER_TICKET_UNAVAILABLE_ERROR,
  OwnerTicketUnavailableError,
} from "../personal-contract/owner-ticket.js";
import { createProjectResolver } from "../projects/project-resolver.js";
import {
  WIDGET_CALLER_TOKEN_HEADER,
  widgetCallerVerified,
} from "../shared/widget-caller-token.js";
import type { TaskStore } from "../taskflow/store.js";
import { hostWithoutPort } from "../web-sso/policy.js";

const LOCAL_HOSTS = new Set(["localhost", "127.0.0.1", "[::1]"]);
const PROXY_HEADERS = [
  "cf-ray",
  "cf-connecting-ip",
  "cf-access-jwt-assertion",
  "forwarded",
  "x-forwarded-for",
  "x-forwarded-host",
  "x-forwarded-proto",
  "x-real-ip",
];

const CreateTaskSchema = z.object({
  request_id: z.string().uuid(),
  project: z.string().trim().min(1).max(128),
  title: z.string().trim().min(1).max(400),
  body: z.string().trim().min(1).max(15_000),
  kind: z.string().trim().min(1).max(50).optional(),
  due_at: z.string().datetime({ offset: true }).nullable().optional(),
}).strict();

const CreateInstructionSchema = z.object({
  request_id: z.string().uuid(),
  project: z.string().trim().min(1).max(128),
  text: z.string().trim().min(1).max(15_000),
  task_reference: z.string().trim().min(1).max(256).nullable().optional(),
  stages: z.unknown().optional(),
  commander: z.unknown().optional(),
}).strict();

const SessionInputSchema = z.object({
  request_id: z.string().uuid(),
  session_id: z.string().trim().min(1).max(128),
  text: z.string().min(1).max(4000),
}).strict();

export interface DeliverOwnerWidgetSessionInputResult {
  readonly ok: boolean;
  readonly status: number;
  readonly ts?: number;
  readonly error?: string;
}

export interface OwnerEntryApiDeps {
  readonly widgetCallerToken: string | null;
  readonly deviceKeys: Pick<OwnerDeviceKeysService, "verify">;
  readonly receipts: OwnerEntryReceiptsStore;
  readonly projectCodes: Pick<ProjectCodesRepo, "list">;
  readonly sessions: Pick<SessionsRepo, "listSessions" | "findSession">;
  readonly taskStore: TaskStore;
  readonly launchProposals: Pick<LaunchProposalsService, "createOrFind" | "list" | "run">;
  /** /v1/sessions/:id/inject へ source="owner-widget" を配信する口。 */
  readonly deliverSessionInput: (
    sessionId: string,
    text: string,
  ) => Promise<DeliverOwnerWidgetSessionInputResult>;
  /** セッション秘密の強制 (段 6)。ON のとき、起点の記録が無いセッションを本人のセッションとして扱わない。 */
  readonly enforceSessionSecret?: () => boolean;
  readonly now?: () => number;
}

interface StoredResponse {
  readonly status: number;
  readonly body: unknown;
}

function isDirectLoopback(c: Context): boolean {
  if (c.get("concordiaWebIdentity" as never)) return false;
  if (PROXY_HEADERS.some((header) => c.req.header(header) !== undefined)) return false;
  const host = c.req.header("host");
  if (host && !LOCAL_HOSTS.has(hostWithoutPort(host))) return false;
  return true;
}

export function ownerEntryRouter(deps: OwnerEntryApiDeps): Hono {
  const app = new Hono();
  const now = deps.now ?? Date.now;
  const inFlight = new Map<string, Promise<StoredResponse>>();

  // 全口: Cache-Control: no-store + loopback 直接接続 + x-concordia-widget-caller 必須
  app.use("*", async (c, next) => {
    c.header("cache-control", "no-store");
    if (!isDirectLoopback(c)) {
      return c.json({ error: "loopback_required" }, 403);
    }
    if (!deps.widgetCallerToken) {
      return c.json({ error: "widget_caller_token_not_configured" }, 403);
    }
    const presentedCaller = c.req.header(WIDGET_CALLER_TOKEN_HEADER);
    if (!presentedCaller || !presentedCaller.trim()) {
      return c.json({ error: "widget_caller_token_required" }, 401);
    }
    if (!widgetCallerVerified(presentedCaller, deps.widgetCallerToken)) {
      return c.json({ error: "widget_caller_token_mismatch" }, 403);
    }
    await next();
  });

  // 全 POST: x-concordia-owner-device (有効な端末の鍵) 必須 (CC-UL-INV-11)
  app.use("*", async (c, next) => {
    if (c.req.method !== "POST") {
      await next();
      return;
    }
    try {
      const verification = await deps.deviceKeys.verify(
        c.req.header(OWNER_DEVICE_KEY_HEADER),
        { endpoint: c.req.path },
      );
      if (!verification.ok) {
        return c.json(
          { error: "owner_device_key_rejected", reason: verification.reason },
          403,
        );
      }
    } catch (err) {
      if (err instanceof OwnerDeviceKeyUnavailableError) {
        return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: OWNER_DEVICE_KEY_UNAVAILABLE_ERROR }, 503);
    }
    await next();
  });

  async function withIdempotentReceipt(
    endpoint: string,
    requestId: string,
    execute: () => Promise<{ readonly status: number; readonly body: unknown; readonly persist: boolean }>,
  ): Promise<StoredResponse> {
    const existing = await deps.receipts.find(endpoint, requestId);
    if (existing) {
      return { status: existing.status_code, body: existing.body };
    }
    const flightKey = `${endpoint}:${requestId}`;
    const active = inFlight.get(flightKey);
    if (active) {
      return await active;
    }

    const work = (async (): Promise<StoredResponse> => {
      const again = await deps.receipts.find(endpoint, requestId);
      if (again) {
        return { status: again.status_code, body: again.body };
      }
      const outcome = await execute();
      if (outcome.persist) {
        await deps.receipts.save({
          endpoint,
          requestId,
          statusCode: outcome.status,
          body: outcome.body,
          createdAt: Math.floor(now()),
        });
      }
      return { status: outcome.status, body: outcome.body };
    })();

    inFlight.set(flightKey, work);
    try {
      return await work;
    } finally {
      if (inFlight.get(flightKey) === work) {
        inFlight.delete(flightKey);
      }
    }
  }

  app.get("/options", async (c) => {
    const projectRows = deps.projectCodes
      .list()
      .slice()
      .sort((a, b) => a.code.localeCompare(b.code));
    const resolver = createProjectResolver(projectRows);
    const activeSessions = await deps.sessions.listSessions({ status: "active" });

    const ownerSessionOptions = { requireExplicitSelf: deps.enforceSessionSecret?.() === true };
    const sessions = selectOwnerEntrySessionOptions(activeSessions, (repoPath, metadata) => {
      if (metadata) {
        try {
          const parsed = JSON.parse(metadata) as Record<string, unknown>;
          if (typeof parsed.project === "string" && parsed.project.trim()) {
            const matched = resolveProjectCodeRow(parsed.project, projectRows);
            if (matched) return matched.code;
            return parsed.project.trim();
          }
        } catch {
          // ignore malformed metadata (already excluded by isOwnerPersonalSession)
        }
      }
      return resolver.codeForRepo(repoPath);
    }, ownerSessionOptions);

    return c.json({
      projects: projectRows.map((row) => ({
        code: row.code,
        project: row.project,
      })),
      sessions,
      commanders: [...OWNER_ENTRY_COMMANDERS],
    });
  });

  app.post("/tasks", async (c) => {
    const rawBody = await c.req.json().catch(() => null);
    const parsed = CreateTaskSchema.safeParse(rawBody);
    if (!parsed.success) {
      return c.json({ error: "invalid_owner_entry_task", message: parsed.error.message }, 400);
    }
    const input = parsed.data;
    const projectRow = resolveProjectCodeRow(input.project, deps.projectCodes.list());
    if (!projectRow) {
      return c.json({ error: "unknown_project", project: input.project }, 400);
    }
    if (!deps.taskStore.create) {
      return c.json({ error: "actio_task_store_unavailable" }, 503);
    }

    try {
      const response = await withIdempotentReceipt("tasks", input.request_id, async () => {
        const kind = input.kind ?? "実装";
        const sourceRef = `owner-entry:widget:${input.request_id}`;
        const createdTask = await deps.taskStore.create!({
          repoPath: projectRow.repo_path,
          subsidiaryId: null,
          sourceRef,
          title: input.title,
          body: input.body,
          kind,
          memoryLinks: [],
          dueAt: input.due_at ?? null,
        });

        let proposalId: string | null = null;
        if (isImplementationTaskKind(kind)) {
          const { proposal } = await deps.launchProposals.createOrFind({
            kind: "owner-task",
            sourceKey: `owner-entry:widget:task:${input.request_id}`,
            project: projectRow.code,
            title: input.title,
            body: input.body,
            taskReference: createdTask.path,
            originRef: sourceRef,
            issuer: "owner-widget",
          });
          proposalId = proposal.id;
        }

        return {
          status: 201,
          persist: true,
          body: {
            ok: true,
            request_id: input.request_id,
            reference: createdTask.path,
            project: projectRow.code,
            repo_path: createdTask.repoPath,
            kind,
            status: createdTask.runtime?.status ?? "open",
            ...(proposalId ? { proposal_id: proposalId } : {}),
          },
        };
      });
      return c.json(response.body, response.status as 200);
    } catch (err) {
      if (err instanceof OwnerEntryReceiptsUnavailableError) {
        return c.json({ error: err.code }, 503);
      }
      if (err instanceof LaunchProposalUnavailableError) {
        return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: "owner_entry_task_failed" }, 503);
    }
  });

  app.post("/instructions", async (c) => {
    const rawBody = await c.req.json().catch(() => null);
    const parsed = CreateInstructionSchema.safeParse(rawBody);
    if (!parsed.success) {
      return c.json({ error: "invalid_owner_entry_instruction", message: parsed.error.message }, 400);
    }
    const input = parsed.data;

    let stages: readonly LaunchStage[];
    let commander: LaunchCommander;
    try {
      stages = input.stages === undefined ? DEFAULT_LAUNCH_STAGES : validateStages(input.stages);
      commander = input.commander === undefined ? "claude" : validateCommander(input.commander);
    } catch (err) {
      if (err instanceof InvalidLaunchProposalInputError) {
        return c.json({ error: err.code, message: err.message }, 400);
      }
      throw err;
    }

    const projectRow = resolveProjectCodeRow(input.project, deps.projectCodes.list());
    if (!projectRow) {
      return c.json({ error: "unknown_project", project: input.project }, 400);
    }

    try {
      const response = await withIdempotentReceipt("instructions", input.request_id, async () => {
        const taskRef = input.task_reference ?? null;
        let proposalId: string;
        let runNote: string | null = null;

        if (taskRef) {
          const existingProposals = await deps.launchProposals.list({ kind: "owner-task", limit: 200 });
          const matched = existingProposals.find((row) => row.task_reference === taskRef);
          if (matched) {
            proposalId = matched.id;
            if (input.text !== matched.body) {
              runNote = input.text;
            }
          } else {
            const { proposal } = await deps.launchProposals.createOrFind({
              kind: "owner-task",
              sourceKey: `owner-entry:widget:instruction:${input.request_id}`,
              project: projectRow.code,
              title: deriveInstructionTitle(input.text),
              body: input.text,
              taskReference: taskRef,
              originRef: `owner-entry:widget:${input.request_id}`,
              issuer: "owner-widget",
            });
            proposalId = proposal.id;
          }
        } else {
          const { proposal } = await deps.launchProposals.createOrFind({
            kind: "owner-task",
            sourceKey: `owner-entry:widget:instruction:${input.request_id}`,
            project: projectRow.code,
            title: deriveInstructionTitle(input.text),
            body: input.text,
            taskReference: null,
            originRef: `owner-entry:widget:${input.request_id}`,
            issuer: "owner-widget",
          });
          proposalId = proposal.id;
        }

        const outcome = await deps.launchProposals.run(proposalId, {
          stages,
          commander,
          target: "hq-pc",
          ...(runNote ? { note: runNote } : {}),
          requestId: input.request_id,
          issuedBy: "owner",
          issuedVia: "widget-instruction",
          evidence: "widget-caller+owner-device",
          ownerEntry: OWNER_ENTRY_WIDGET,
        });

        if (!outcome.launched) {
          return {
            status: 502,
            persist: true,
            body: {
              ok: false,
              error: outcome.error ?? "launch_failed",
              request_id: input.request_id,
              status: "launch_failed",
              proposal_id: outcome.proposal.id,
              ticket_id: outcome.proposal.ticket_id,
            },
          };
        }

        return {
          status: 200,
          persist: true,
          body: {
            ok: true,
            request_id: input.request_id,
            status: "launched",
            proposal_id: outcome.proposal.id,
            ticket_id: outcome.proposal.ticket_id,
            launch_origin: outcome.launchOrigin ?? "self",
            owner_entry: OWNER_ENTRY_WIDGET,
            session_id: outcome.proposal.launched_session_id,
            ...(outcome.spawnId ? { spawn_id: outcome.spawnId } : {}),
            replayed: outcome.replayed,
          },
        };
      });
      return c.json(response.body, response.status as 200);
    } catch (err) {
      if (err instanceof InvalidLaunchProposalInputError) {
        return c.json({ error: err.code, message: err.message }, 400);
      }
      if (err instanceof LaunchProposalNotFoundError) {
        return c.json({ error: err.code }, 404);
      }
      if (err instanceof LaunchProposalStateConflictError) {
        return c.json({ error: err.code, state: err.currentState }, 409);
      }
      if (err instanceof OwnerTicketUnavailableError) {
        return c.json({ error: OWNER_TICKET_UNAVAILABLE_ERROR }, 503);
      }
      if (err instanceof LaunchProposalUnavailableError) {
        return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
      }
      if (err instanceof OwnerEntryReceiptsUnavailableError) {
        return c.json({ error: err.code }, 503);
      }
      return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
    }
  });

  app.post("/session-inputs", async (c) => {
    const rawBody = await c.req.json().catch(() => null);
    const parsed = SessionInputSchema.safeParse(rawBody);
    if (!parsed.success) {
      return c.json({ error: "invalid_owner_entry_session_input", message: parsed.error.message }, 400);
    }
    const input = parsed.data;

    try {
      const response = await withIdempotentReceipt("session-inputs", input.request_id, async () => {
        const session = await deps.sessions.findSession(input.session_id);
        const targetDecision = validateOwnerEntrySessionTarget(session, {
          requireExplicitSelf: deps.enforceSessionSecret?.() === true,
        });
        if (!targetDecision.ok) {
          return {
            status: targetDecision.status,
            persist: false,
            body: { error: targetDecision.error },
          };
        }

        const delivered = await deps.deliverSessionInput(input.session_id, input.text);
        if (!delivered.ok) {
          return {
            status: delivered.status,
            persist: false,
            body: { error: delivered.error ?? "session_input_failed" },
          };
        }

        return {
          status: 200,
          persist: true,
          body: {
            ok: true,
            request_id: input.request_id,
            session_id: input.session_id,
            source: "owner-widget",
            ...(delivered.ts !== undefined ? { ts: delivered.ts } : {}),
          },
        };
      });
      return c.json(response.body, response.status as 200);
    } catch (err) {
      if (err instanceof OwnerEntryReceiptsUnavailableError) {
        return c.json({ error: err.code }, 503);
      }
      return c.json({ error: "session_input_failed" }, 503);
    }
  });

  return app;
}
