/**
 * /v1/launch-proposals — 起動の提案と実装カードの HTTP API。
 *
 * - loopback・管理トークン (`x-concordia-admin-token` / adminActorGuard) 必須 (CC-UL-INV-08)。
 *   管理トークン無しは 401/403 で一覧も実行も見送りもできない。
 * - GET  /v1/launch-proposals            一覧 (?state=&kind=&limit=&offset=)
 * - POST /v1/launch-proposals/:id/run    工程・司令塔・実行先・メモを指定して実行 ({ stages?, commander, note?, request_id?, target? })
 * - POST /v1/launch-proposals/:id/dismiss 見送り ({ reason? })
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { Hono } from "hono";
import type { AdminActorGuard } from "./admin-actor-guard.js";
import { clampListLimit, clampListOffset } from "../db/list-limit.js";
import {
  OWNER_TICKET_UNAVAILABLE_ERROR,
  OwnerTicketUnavailableError,
} from "../personal-contract/owner-ticket.js";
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

export interface LaunchProposalsApiDeps {
  launchProposals: Pick<LaunchProposalsService, "list" | "listTargets" | "run" | "dismiss">;
  authorize: AdminActorGuard;
}

function isPlainObject(value: unknown): value is Record<string, unknown> {
  return typeof value === "object" && value !== null && !Array.isArray(value);
}

export function launchProposalsRouter(deps: LaunchProposalsApiDeps): Hono {
  const app = new Hono();
  app.use("*", async (c, next) => {
    c.header("cache-control", "no-store");
    await next();
  });

  app.get("/", deps.authorize, async (c) => {
    const limit = clampListLimit(c.req.query("limit"));
    const offset = clampListOffset(c.req.query("offset"));
    const rawState = (c.req.query("state") ?? "").trim();
    const rawKind = (c.req.query("kind") ?? "").trim();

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
      const proposals = await deps.launchProposals.list({ state, kind, limit, offset });
      const targets = deps.launchProposals.listTargets();
      return c.json({ proposals, targets, limit, offset });
    } catch (err) {
      if (err instanceof LaunchProposalUnavailableError) {
        return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
    }
  });

  app.get("/targets", deps.authorize, async (c) => {
    try {
      const targets = deps.launchProposals.listTargets();
      return c.json({ targets });
    } catch {
      return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
    }
  });

  app.post("/:id/run", deps.authorize, async (c) => {
    const id = c.req.param("id");
    const body = await c.req.json().catch(() => null);
    if (!isPlainObject(body)) {
      return c.json({ error: "invalid_launch_proposal_input", message: "request body must be a JSON object" }, 400);
    }

    try {
      const outcome = await deps.launchProposals.run(id, {
        stages: body.stages,
        commander: body.commander,
        target: body.target,
        note: body.note,
        requestId: body.request_id,
        issuedBy: "owner",
        evidence: "admin-token",
      });

      if (outcome.forwarded) {
        return c.json({
          proposal: outcome.proposal,
          launched: false,
          forwarded: true,
          ...(outcome.targetSiteId ? { target_site_id: outcome.targetSiteId } : {}),
          replayed: outcome.replayed,
        });
      }

      if (!outcome.launched) {
        return c.json(
          {
            error: outcome.error ?? "launch_failed",
            proposal: outcome.proposal,
            launched: false,
            replayed: outcome.replayed,
          },
          502,
        );
      }

      return c.json({
        proposal: outcome.proposal,
        launched: true,
        replayed: outcome.replayed,
        launch_origin: outcome.launchOrigin ?? "self",
        ...(outcome.spawnId ? { spawn_id: outcome.spawnId } : {}),
      });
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
      return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
    }
  });

  app.post("/:id/dismiss", deps.authorize, async (c) => {
    const id = c.req.param("id");
    const rawBody = await c.req.text();
    let reason: unknown = undefined;
    if (rawBody.trim()) {
      let parsed: unknown;
      try {
        parsed = JSON.parse(rawBody);
      } catch {
        return c.json({ error: "invalid_launch_proposal_input", message: "invalid JSON body" }, 400);
      }
      if (!isPlainObject(parsed)) {
        return c.json({ error: "invalid_launch_proposal_input", message: "request body must be a JSON object" }, 400);
      }
      reason = parsed.reason;
    }

    try {
      const proposal = await deps.launchProposals.dismiss(id, reason);
      return c.json({ proposal });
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
      if (err instanceof LaunchProposalUnavailableError) {
        return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR }, 503);
    }
  });

  return app;
}
