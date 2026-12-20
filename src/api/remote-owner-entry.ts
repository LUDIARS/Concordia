/**
 * /v1/remote-owner-entry — 本人のリモート MCP (dots 等) 向け Concordia 入口 API (段 9)。
 *
 * - 全口 loopback 直接接続のみ・Cache-Control: no-store・`x-concordia-remote-caller` 必須 (fail-closed)。
 *   トークン無し・不一致・未設定・指令ブリッジの鍵 (`x-excubitor-token`) のみの要求は 401/403 で断る。
 * - POST /v1/remote-owner-entry/instructions
 *   カードの承認を挟まずに提案を作成/取得し、券 (`remote-instruction` / `remote-caller-token`) を発行・使用済みにして
 *   段 2 の単一の起動口 (`ProposalLaunchPort` / `LaunchProposalsService.run`) 経由で司令塔を 1 回だけ起動する。
 *   同じ `request_id` の再送は `owner_entry_receipts` でべき等に最初の結果を返し、提案も券も起動も増やさない。
 *   Nexus を直接呼ぶコードは置かない。
 * - GET  /v1/remote-owner-entry/progress
 *   提案一覧 (`launch_proposals`) と紐づく起動セッションの進み具合 (status / work_phase / plan / progress_status) を読み取る。
 * - GET  /v1/remote-owner-entry/proposals/:id
 *   単一提案と紐づく起動セッションの進み具合を読み取る。
 *   読み取り口はいずれも読み取り専用で、起動も設定変更も行わない。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 * @implements spec/plan/tasks/2026-12-19-unattended-launch-neon.md — 段 9
 */

import { Hono, type Context } from "hono";
import { clampListLimit, clampListOffset } from "../db/list-limit.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import {
  InvalidLaunchProposalInputError,
  LAUNCH_PROPOSAL_UNAVAILABLE_ERROR,
  LaunchProposalNotFoundError,
  LaunchProposalSiteTargetUnavailableError,
  LaunchProposalStateConflictError,
  LaunchProposalUnavailableError,
  isLaunchProposalKind,
  isLaunchProposalState,
  type LaunchProposalKind,
  type LaunchProposalState,
} from "../launch-proposals/proposal-domain.js";
import type { LaunchProposalsService } from "../launch-proposals/service.js";
import { resolveProjectCodeRow } from "../owner-widget-entry/owner-entry-policy.js";
import {
  OwnerEntryReceiptsUnavailableError,
  type OwnerEntryReceiptsStore,
} from "../owner-widget-entry/receipts-repo.js";
import {
  OWNER_TICKET_UNAVAILABLE_ERROR,
  OwnerTicketUnavailableError,
} from "../personal-contract/owner-ticket.js";
import {
  OWNER_ENTRY_REMOTE_MCP,
  REMOTE_OWNER_ENTRY_INSTRUCTION_RECEIPT_ENDPOINT,
  evaluateRemoteCallerAccess,
  parseRemoteInstructionInput,
  projectRemoteProposalProgress,
  summarizeProposalStates,
} from "../remote-owner-entry/policy.js";
import { REMOTE_CALLER_TOKEN_HEADER } from "../shared/remote-caller-token.js";
import type { SessionRow } from "../shared/types.js";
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

export interface RemoteOwnerEntryApiDeps {
  readonly remoteCallerToken: string | null;
  readonly receipts: OwnerEntryReceiptsStore;
  readonly projectCodes: Pick<ProjectCodesRepo, "list">;
  readonly sessions: Pick<SessionsRepo, "findSession">;
  readonly launchProposals: Pick<LaunchProposalsService, "createOrFind" | "findById" | "list" | "run">;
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

function combineRunNote(explicitNote: string | null, extraInstructionText: string | null): string | null {
  if (explicitNote && extraInstructionText) {
    return `${extraInstructionText}\n\n${explicitNote}`.slice(0, 4_000);
  }
  return explicitNote ?? extraInstructionText;
}

export function remoteOwnerEntryRouter(deps: RemoteOwnerEntryApiDeps): Hono {
  const app = new Hono();
  const now = deps.now ?? Date.now;
  const inFlight = new Map<string, Promise<StoredResponse>>();

  // 全口: Cache-Control: no-store + loopback 直接接続 + x-concordia-remote-caller 必須 (fail-closed)
  app.use("*", async (c, next) => {
    c.header("cache-control", "no-store");
    const access = evaluateRemoteCallerAccess({
      directLoopback: isDirectLoopback(c),
      presentedToken: c.req.header(REMOTE_CALLER_TOKEN_HEADER),
      configuredToken: deps.remoteCallerToken,
    });
    if (!access.ok) {
      return c.json({ error: access.error }, access.status);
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

  app.post("/instructions", async (c) => {
    const rawBody = await c.req.json().catch(() => null);
    const parsed = parseRemoteInstructionInput(rawBody);
    if (!parsed.ok) {
      return c.json({ error: parsed.error, message: parsed.message }, 400);
    }
    const input = parsed.value;

    const projectRow = resolveProjectCodeRow(input.project, deps.projectCodes.list());
    if (!projectRow) {
      return c.json({ error: "unknown_project", project: input.project }, 400);
    }

    try {
      const response = await withIdempotentReceipt(
        REMOTE_OWNER_ENTRY_INSTRUCTION_RECEIPT_ENDPOINT,
        input.requestId,
        async () => {
          let proposalId: string;
          let runNote: string | null = input.note;

          if (input.taskReference) {
            const existingProposals = await deps.launchProposals.list({ kind: "owner-task", limit: 200 });
            const matched = existingProposals.find((row) => row.task_reference === input.taskReference);
            if (matched) {
              proposalId = matched.id;
              const extraText = input.text !== matched.body ? input.text : null;
              runNote = combineRunNote(input.note, extraText);
            } else {
              const { proposal } = await deps.launchProposals.createOrFind({
                kind: "owner-task",
                sourceKey: input.sourceKey,
                project: projectRow.code,
                title: input.title,
                body: input.text,
                taskReference: input.taskReference,
                preferredTarget: input.target,
                originRef: `remote-owner-entry:${input.requestId}`,
                issuer: input.issuer ?? OWNER_ENTRY_REMOTE_MCP,
              });
              proposalId = proposal.id;
            }
          } else {
            const { proposal } = await deps.launchProposals.createOrFind({
              kind: "owner-task",
              sourceKey: input.sourceKey,
              project: projectRow.code,
              title: input.title,
              body: input.text,
              taskReference: null,
              preferredTarget: input.target,
              originRef: `remote-owner-entry:${input.requestId}`,
              issuer: input.issuer ?? OWNER_ENTRY_REMOTE_MCP,
            });
            proposalId = proposal.id;
          }

          const outcome = await deps.launchProposals.run(proposalId, {
            stages: input.stages,
            commander: input.commander,
            target: input.target,
            ...(runNote ? { note: runNote } : {}),
            requestId: input.requestId,
            issuedBy: input.issuedBy,
            issuedVia: "remote-instruction",
            evidence: "remote-caller-token",
            ownerEntry: OWNER_ENTRY_REMOTE_MCP,
          });

          if (outcome.forwarded) {
            return {
              status: 202,
              persist: true,
              body: {
                ok: true,
                request_id: input.requestId,
                status: "site_pending",
                proposal_id: outcome.proposal.id,
                forwarded: true,
                ...(outcome.targetSiteId ? { target_site_id: outcome.targetSiteId } : {}),
                replayed: outcome.replayed,
              },
            };
          }

          if (!outcome.launched) {
            return {
              status: 502,
              persist: true,
              body: {
                ok: false,
                error: outcome.error ?? "launch_failed",
                request_id: input.requestId,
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
              request_id: input.requestId,
              status: "launched",
              proposal_id: outcome.proposal.id,
              ticket_id: outcome.proposal.ticket_id,
              issued_via: "remote-instruction",
              evidence: "remote-caller-token",
              launch_origin: outcome.launchOrigin ?? "self",
              owner_entry: OWNER_ENTRY_REMOTE_MCP,
              session_id: outcome.proposal.launched_session_id,
              ...(outcome.spawnId ? { spawn_id: outcome.spawnId } : {}),
              stages: outcome.proposal.selected_stages ?? [...input.stages],
              commander: outcome.proposal.selected_commander ?? input.commander,
              target: outcome.proposal.selected_target ?? input.target,
              issuer: outcome.proposal.issuer,
              replayed: outcome.replayed,
            },
          };
        },
      );
      return c.json(response.body, response.status as 200);
    } catch (err) {
      if (err instanceof InvalidLaunchProposalInputError) {
        return c.json({ error: err.code, message: err.message }, 400);
      }
      if (err instanceof LaunchProposalNotFoundError) {
        return c.json({ error: err.code }, 404);
      }
      if (err instanceof LaunchProposalSiteTargetUnavailableError) {
        return c.json({ error: err.code, site_id: err.siteId, reason: err.reason, message: err.message }, 409);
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

  app.get("/progress", async (c) => {
    const limit = clampListLimit(c.req.query("limit"));
    const offset = clampListOffset(c.req.query("offset"));
    const rawState = (c.req.query("state") ?? "").trim();
    const rawKind = (c.req.query("kind") ?? "").trim();
    const rawProject = (c.req.query("project") ?? "").trim();

    let state: LaunchProposalState | undefined;
    if (rawState) {
      if (!isLaunchProposalState(rawState)) {
        return c.json({ error: "invalid_launch_proposal_input", message: `unknown state: ${rawState}` }, 400);
      }
      state = rawState;
    }

    let kind: LaunchProposalKind | undefined;
    if (rawKind) {
      if (!isLaunchProposalKind(rawKind)) {
        return c.json({ error: "invalid_launch_proposal_input", message: `unknown kind: ${rawKind}` }, 400);
      }
      kind = rawKind;
    }

    try {
      let proposals = rawProject
        ? await deps.launchProposals.list({ state, kind, limit: 200, offset: 0 })
        : await deps.launchProposals.list({ state, kind, limit, offset });

      if (rawProject) {
        const matchedRow = resolveProjectCodeRow(rawProject, deps.projectCodes.list());
        const targetCode = matchedRow?.code.toLowerCase() ?? rawProject.toLowerCase();
        const targetName = matchedRow?.project.toLowerCase() ?? rawProject.toLowerCase();
        proposals = proposals
          .filter((proposal) => {
            const p = proposal.project?.trim().toLowerCase();
            return p === targetCode || p === targetName;
          })
          .slice(offset, offset + limit);
      }

      const uniqueSessionIds = Array.from(
        new Set(
          proposals
            .map((proposal) => proposal.launched_session_id)
            .filter((sid): sid is string => typeof sid === "string" && sid.trim().length > 0),
        ),
      );

      const sessionEntries = await Promise.all(
        uniqueSessionIds.map(async (sid): Promise<[string, SessionRow | null]> => [
          sid,
          await deps.sessions.findSession(sid),
        ]),
      );
      const sessionById = new Map<string, SessionRow | null>(sessionEntries);

      const items = proposals.map((proposal) =>
        projectRemoteProposalProgress(
          proposal,
          proposal.launched_session_id ? sessionById.get(proposal.launched_session_id) ?? null : null,
        ),
      );

      return c.json({
        items,
        counts: summarizeProposalStates(proposals),
        limit,
        offset,
      });
    } catch (err) {
      if (err instanceof LaunchProposalUnavailableError) {
        return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
    }
  });

  app.get("/proposals/:id", async (c) => {
    const id = c.req.param("id");
    try {
      const proposal = await deps.launchProposals.findById(id);
      if (!proposal) {
        return c.json({ error: "launch_proposal_not_found" }, 404);
      }
      const session = proposal.launched_session_id
        ? await deps.sessions.findSession(proposal.launched_session_id)
        : null;
      return c.json(projectRemoteProposalProgress(proposal, session));
    } catch (err) {
      if (err instanceof LaunchProposalUnavailableError) {
        return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
    }
  });

  return app;
}
