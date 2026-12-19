import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DeskRepository } from "../desk/repository.js";
import { DeskService } from "../desk/service.js";
import { LaunchProposalsRepository } from "../launch-proposals/repository.js";
import { LaunchProposalsService } from "../launch-proposals/service.js";
import { deskRouter } from "./desk.js";
import { createDeskAgentIntake } from "./desk-agent-intake.js";

function setup(enabled = true) {
  let seq = 0;
  const service = new DeskService(new DeskRepository(testDbPort(makeTestDb())), { now: () => 1, id: () => `req-${++seq}`, isEnabled: () => enabled });
  const app = deskRouter({
    service,
    cardsForSession: () => [{ id: "c1", card_kind: "human_judgment", summary: "判断", state: "open", priority: "normal", raised_at: 1, closed_at: null }],
    sessionLinks: async (id) => ({ discord: null, web: `http://cc/sessions/${id}` }),
  });
  const post = (body: unknown) => app.request("/requests", { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
  return { app, post, service };
}

describe("/v1/desk", () => {
  it("routes agent bridge intake to launch_proposals (agent-request) without touching DeskService", async () => {
    const db = makeTestDb();
    const port = testDbPort(db);
    let id = 0;
    const service = new DeskService(new DeskRepository(port), {
      now: () => 1, id: () => `req-${++id}`, isEnabled: () => false,
      projects: () => [{ code: "Cc", name: "Concordia", repoPath: "/repos/Concordia" }],
    });
    const launchProposals = new LaunchProposalsService({
      store: new LaunchProposalsRepository(port),
      launchPort: {
        async issueAndConsumeTicket() { throw new Error("must not issue ticket on intake"); },
        async launchCommanderWithTicket() { throw new Error("must not launch on intake"); },
      },
    });
    const intake = createDeskAgentIntake({
      launchProposals,
      isControlSession: (sessionId) => sessionId === "control-session",
    });
    const input = { request_id: "req-1", project: "Cc", body: "依頼" };
    const first = await intake(input, true);
    expect(first.status).toBe(202);
    expect(first.body).toMatchObject({ kind: "agent-request", state: "pending", issuer: "dots", duplicate: false, launched: false });
    const retry = await intake(input, true);
    expect(retry.status).toBe(200);
    expect(retry.body).toMatchObject({ proposal_id: (first.body as { proposal_id: string }).proposal_id, duplicate: true });
    expect((await intake({ ...input, session_id: "control-session" }, true)).status).toBe(403);
    expect((await intake({ request_id: "req-2", project: "Cc", body: "管制からの提案", session_id: "control-session" }, false)).status).toBe(202);
    expect(await launchProposals.list({ kind: "agent-request" })).toHaveLength(2);
    expect(await service.list()).toHaveLength(0);
  });

  it("accepts once per client request id and returns the same request on retry (CC-V5-INV-01)", async () => {
    const { app, post } = setup();
    const first = await post({ client_request_id: "abcdefgh-1", body: "依頼", provider: "codex" });
    expect(first.status).toBe(202);
    const created = (await first.json()).request;
    const retry = await post({ client_request_id: "abcdefgh-1", body: "依頼", provider: "codex" });
    expect(retry.status).toBe(200);
    expect((await retry.json()).request.id).toBe(created.id);
    expect((await post({ client_request_id: "abcdefgh-1", body: "別", provider: "codex" })).status).toBe(409);
    const list = await (await app.request("/requests")).json();
    expect(list.requests).toHaveLength(1);
    expect(list.requests[0]).toMatchObject({ origin: "web", requester: "web", provider: "codex", state: "accepted", links: null });
  });

  it("accepts the Discord request key used by the window channel", async () => {
    const { post } = setup();
    const response = await post({ request_key: "discord:1:2", body: "依頼", requester: "999" });
    expect(response.status).toBe(202);
    expect((await response.json()).request).toMatchObject({ origin: "discord", requester: "999", provider: "claude" });
  });

  // 拒否された入力は何も書き込まないので、 有効な desk は 1 つを使い回す (DB 作成ごとに全 migration が走り重い)。
  it("rejects bad input, disabled desk and unknown ids", async () => {
    const { app, post } = setup();
    expect((await post({ client_request_id: "x", body: "a" })).status).toBe(400);
    expect((await post({ client_request_id: "abcdefgh-1", request_key: "discord:1:2", body: "a" })).status).toBe(400);
    expect((await post({ client_request_id: "abcdefgh-1", body: "   " })).status).toBe(400);
    expect((await setup(false).post({ client_request_id: "abcdefgh-1", body: "a" })).status).toBe(503);
    expect((await app.request("/requests/none")).status).toBe(404);
  }, 30_000);

  it("shows the session links and cards on the detail once the request runs", async () => {
    const { app, post, service } = setup();
    const { request } = await (await post({ client_request_id: "abcdefgh-1", body: "依頼" })).json();
    const row = (await service.repo.find(request.id))!;
    const launching = (await service.repo.transition(row, { state: "launching", spawn_id: "s", launch_deadline_at: 10 }, 2))!;
    await service.repo.transition(launching, { state: "running", session_id: "sess-1" }, 3);
    const detail = await (await app.request(`/requests/${request.id}`)).json();
    expect(detail.request).toMatchObject({ state: "running", open_cards: 1, links: { web: "http://cc/sessions/sess-1" } });
    expect(detail.cards).toHaveLength(1);
    expect(detail.gen5Stage).toBeNull();
  });
});
