/**
 * GET /v1/owner-tickets — 本人の券 (owner_tickets) の読み取り専用監査 API。
 *
 * - loopback・管理トークン (`x-concordia-admin-token` / adminActorGuard) 必須。
 * - 券を作る HTTP の口 (POST/PUT/PATCH/DELETE) は作らない (CC-UL-INV-05)。
 * - 保存先障害時は 503 `{ error: "owner_ticket_unavailable" }` を返す (CC-UL-INV-10)。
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
import type { OwnerTicketService } from "../personal-contract/owner-ticket-service.js";

export interface OwnerTicketsApiDeps {
  ownerTickets: Pick<OwnerTicketService, "list">;
  authorize: AdminActorGuard;
}

export function ownerTicketsRouter(deps: OwnerTicketsApiDeps): Hono {
  const app = new Hono();

  app.get("/", deps.authorize, async (c) => {
    const limit = clampListLimit(c.req.query("limit"));
    const offset = clampListOffset(c.req.query("offset"));
    const proposalId = (c.req.query("proposal_id") ?? "").trim() || undefined;
    try {
      const tickets = await deps.ownerTickets.list({ limit, offset, proposalId });
      return c.json({ tickets, limit, offset });
    } catch (err) {
      if (err instanceof OwnerTicketUnavailableError) {
        return c.json({ error: OWNER_TICKET_UNAVAILABLE_ERROR }, 503);
      }
      return c.json({ error: OWNER_TICKET_UNAVAILABLE_ERROR }, 503);
    }
  });

  return app;
}
