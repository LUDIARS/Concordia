import { afterEach, describe, expect, it } from "vitest";
import { _resetPendingDelegationSpawns, recordPendingDelegationSpawn } from "../control/pending-delegation-spawns.js";
import {
  OWNER_TICKET_ID_METADATA_KEY,
  OWNER_TICKET_UNAVAILABLE_ERROR,
  OwnerTicketUnavailableError,
} from "../personal-contract/owner-ticket.js";
import { OwnerTicketService, type OwnerTicketsStore } from "../personal-contract/owner-ticket-service.js";
import { makeTestApp, TEST_ADMIN_HEADERS } from "../../tests/helpers/test-app.js";

describe("GET /v1/owner-tickets & session metadata protection (CC-UL-INV-02/04/05/10)", () => {
  afterEach(() => {
    _resetPendingDelegationSpawns();
  });

  it("受け入れ条件 5: GET /v1/owner-tickets は管理トークン必須で、limit/offset/proposal_id に対応し、書き込み HTTP の口が無い", async () => {
    const env = await makeTestApp();
    const t1 = (await env.ownerTickets.issueAndConsume({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-a",
      requestId: "req-1",
      project: "Concordia",
      nowMs: 1_700_000_010_000,
    })).ticket;
    const t2 = (await env.ownerTickets.issueAndConsume({
      issuedVia: "card-approval",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-b",
      requestId: "req-2",
      project: "Concordia",
      nowMs: 1_700_000_020_000,
    })).ticket;

    // 管理トークン無し → 401、トークン不一致 → 403
    const noAuth = await env.app.request("/v1/owner-tickets");
    expect(noAuth.status).toBe(401);
    expect(((await noAuth.json()) as { error: string }).error).toBe("admin_token_required");

    const wrongAuth = await env.app.request("/v1/owner-tickets", {
      headers: { "x-concordia-admin-token": "wrong-token" },
    });
    expect(wrongAuth.status).toBe(403);
    expect(((await wrongAuth.json()) as { error: string }).error).toBe("admin_token_mismatch");

    // 正常取得・フィルタ・ページング
    const ok = await env.app.request("/v1/owner-tickets", { headers: TEST_ADMIN_HEADERS });
    expect(ok.status).toBe(200);
    const body = (await ok.json()) as { tickets: Array<{ id: string }>; limit: number; offset: number };
    expect(body.tickets.map((t) => t.id)).toEqual([t2.id, t1.id]);

    const filtered = await env.app.request("/v1/owner-tickets?proposal_id=prop-a&limit=10&offset=0", {
      headers: TEST_ADMIN_HEADERS,
    });
    expect(filtered.status).toBe(200);
    const filteredBody = (await filtered.json()) as { tickets: Array<{ id: string }> };
    expect(filteredBody.tickets.map((t) => t.id)).toEqual([t1.id]);

    // 券を作る HTTP の口 (POST/PUT/PATCH/DELETE) は存在しない
    for (const method of ["POST", "PUT", "PATCH", "DELETE"]) {
      const res = await env.app.request("/v1/owner-tickets", {
        method,
        headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
        body: JSON.stringify({
          issued_via: "web-instruction",
          evidence: "admin-token",
          issued_by: "owner",
          proposal_id: "prop-forged",
          request_id: "req-forged",
        }),
      });
      expect(res.status).toBe(404);
    }
    expect(await env.ownerTickets.list()).toHaveLength(2);
  }, 30_000);

  it("管理トークン未設定構成では GET /v1/owner-tickets は 403 admin_token_not_configured で拒否する", async () => {
    const env = await makeTestApp({ adminActorToken: null });
    const res = await env.app.request("/v1/owner-tickets", { headers: TEST_ADMIN_HEADERS });
    expect(res.status).toBe(403);
    expect(((await res.json()) as { error: string }).error).toBe("admin_token_not_configured");
  }, 30_000);

  it("受け入れ条件 3: DB 障害時は GET /v1/owner-tickets が 503 owner_ticket_unavailable を返す", async () => {
    const brokenStore: OwnerTicketsStore = {
      async issueAndConsume() { throw new OwnerTicketUnavailableError(); },
      async findById() { throw new OwnerTicketUnavailableError(); },
      async recordLaunchedSession() { throw new OwnerTicketUnavailableError(); },
      async list() { throw new OwnerTicketUnavailableError("db offline"); },
    };
    const env = await makeTestApp({ ownerTickets: new OwnerTicketService(brokenStore) });
    const res = await env.app.request("/v1/owner-tickets", { headers: TEST_ADMIN_HEADERS });
    expect(res.status).toBe(503);
    expect(await res.json()).toEqual({ error: OWNER_TICKET_UNAVAILABLE_ERROR });
  }, 30_000);

  it("受け入れ条件 4: pending spawn の ownerTicketId はセッション metadata に焼かれ launched_session_id に記録されるが、HTTP からの直接書き込みは拒否される", async () => {
    const env = await makeTestApp();
    const { ticket } = await env.ownerTickets.issueAndConsume({
      issuedVia: "web-instruction",
      evidence: "admin-token",
      issuedBy: "owner",
      proposalId: "prop-session",
      requestId: "req-session",
      project: "Concordia",
    });

    // HTTP POST /v1/sessions での owner_ticket_id 直接書き込みは 400 で拒否される
    const forgedStart = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-forged-start",
        provider: "claude-code",
        repo_path: env.logsDir,
        host: "h",
        metadata: { [OWNER_TICKET_ID_METADATA_KEY]: ticket.id },
      }),
    });
    expect(forgedStart.status).toBe(400);

    // pending delegation spawn 経由での正規登録は metadata.owner_ticket_id が焼かれ、券にも launched_session_id が記録される
    recordPendingDelegationSpawn({
      cwd: env.logsDir,
      spawnId: "spawn-ticket-1",
      callName: "neon",
      launchOrigin: "self",
      ownerTicketId: ticket.id,
    });
    const registered = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-ticket-1",
        provider: "claude-code",
        repo_path: env.logsDir,
        host: "h",
        metadata: { concordia_spawn_id: "spawn-ticket-1" },
      }),
    });
    expect(registered.status).toBe(200);
    const registeredBody = (await registered.json()) as {
      session: { metadata: Record<string, unknown> };
    };
    expect(registeredBody.session.metadata[OWNER_TICKET_ID_METADATA_KEY]).toBe(ticket.id);
    expect(registeredBody.session.metadata.launch_origin).toBe("self");

    const storedTicket = await env.ownerTickets.findById(ticket.id);
    expect(storedTicket?.launched_session_id).toBe("sess-ticket-1");

    // HTTP PATCH /v1/sessions/:id での owner_ticket_id 直接書き換えも 400 で拒否される
    const forgedPatch = await env.app.request("/v1/sessions/sess-ticket-1", {
      method: "PATCH",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        metadata: { [OWNER_TICKET_ID_METADATA_KEY]: "ot_forged_99999999" },
      }),
    });
    expect(forgedPatch.status).toBe(400);
  }, 30_000);
});
