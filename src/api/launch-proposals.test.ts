import { afterEach, describe, expect, it } from "vitest";
import { _resetPendingDelegationSpawns } from "../control/pending-delegation-spawns.js";
import type { SpawnRequest, SpawnResult } from "../control/spawner.js";
import {
  LAUNCH_PROPOSAL_ID_METADATA_KEY,
  LAUNCH_PROPOSAL_UNAVAILABLE_ERROR,
  LaunchProposalUnavailableError,
} from "../launch-proposals/proposal-domain.js";
import { LaunchProposalsService, type LaunchProposalsStore } from "../launch-proposals/service.js";
import { OWNER_TICKET_ID_METADATA_KEY } from "../personal-contract/owner-ticket.js";
import { makeTestApp, TEST_ADMIN_HEADERS } from "../../tests/helpers/test-app.js";

describe("/v1/launch-proposals HTTP API & session integration (CC-UL-INV-04/05/08/10/15)", () => {
  afterEach(() => {
    _resetPendingDelegationSpawns();
  });

  it("受け入れ条件 1: 工程 0 個・未知の工程名・不正司令塔は HTTP 400 で断る", async () => {
    const env = await makeTestApp();
    const { proposal } = await env.launchProposals.createOrFind({
      kind: "owner-task",
      sourceKey: "api-invalid-1",
      project: "Concordia",
      title: "検証タスク",
      body: "本文",
    });

    const zeroStages = await env.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: [], commander: "claude" }),
    });
    expect(zeroStages.status).toBe(400);

    const unknownStage = await env.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["design", "deploy"], commander: "claude" }),
    });
    expect(unknownStage.status).toBe(400);

    const unknownCommander = await env.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["design"], commander: "codex" }),
    });
    expect(unknownCommander.status).toBe(400);

    // 失敗した検証で提案の状態や券は変わらない
    expect((await env.launchProposals.findById(proposal.id))?.state).toBe("pending");
    expect(await env.ownerTickets.list()).toHaveLength(0);
  }, 30_000);

  it("受け入れ条件 5: 管理トークンの無い要求は一覧・実行・見送りのいずれも 401/403 で拒否される", async () => {
    const env = await makeTestApp();
    const { proposal } = await env.launchProposals.createOrFind({
      kind: "agent-request",
      sourceKey: "api-auth-1",
      title: "認可テスト",
      body: "本文",
    });

    // ヘッダー無し → 401
    expect((await env.app.request("/v1/launch-proposals")).status).toBe(401);
    expect(
      (await env.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ stages: ["design"], commander: "claude" }),
      })).status,
    ).toBe(401);
    expect(
      (await env.app.request(`/v1/launch-proposals/${proposal.id}/dismiss`, {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ reason: "no auth" }),
      })).status,
    ).toBe(401);

    // トークン不一致 → 403
    const wrong = { "content-type": "application/json", "x-concordia-admin-token": "wrong-token" };
    expect((await env.app.request("/v1/launch-proposals", { headers: wrong })).status).toBe(403);
    expect(
      (await env.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
        method: "POST",
        headers: wrong,
        body: JSON.stringify({ stages: ["design"], commander: "claude" }),
      })).status,
    ).toBe(403);
    expect(
      (await env.app.request(`/v1/launch-proposals/${proposal.id}/dismiss`, {
        method: "POST",
        headers: wrong,
        body: JSON.stringify({}),
      })).status,
    ).toBe(403);

    // 未設定構成 → 403 admin_token_not_configured
    const unconfigured = await makeTestApp({ adminActorToken: null });
    expect((await unconfigured.app.request("/v1/launch-proposals", { headers: TEST_ADMIN_HEADERS })).status).toBe(403);

    // 状態は pending のまま
    expect((await env.launchProposals.findById(proposal.id))?.state).toBe("pending");
  }, 30_000);

  it("受け入れ条件 3 & 6: 実行で 1 回だけ起動し、登録セッションに launch_origin=self・owner_ticket_id・launch_proposal_id が残る", async () => {
    const spawns: SpawnRequest[] = [];
    const env = await makeTestApp({
      sessionSpawn: (req): SpawnResult => {
        spawns.push(req);
        return { ok: true, pid: 777, command: ["lictor", req.provider] };
      },
    });
    const { proposal } = await env.launchProposals.createOrFind({
      kind: "owner-task",
      sourceKey: "api-run-1",
      project: "Concordia",
      title: "段 2 テスト",
      body: "実装を進める。",
    });

    const runReq = () =>
      env.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
        method: "POST",
        headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
        body: JSON.stringify({ stages: ["design", "implement", "refute"], commander: "claude", note: "確認優先" }),
      });

    // 同時 2 回押しでも起動は 1 回だけ
    const [res1, res2] = await Promise.all([runReq(), runReq()]);
    expect(res1.status).toBe(200);
    expect(res2.status).toBe(200);
    expect(spawns).toHaveLength(1);
    expect(spawns[0]!.origin).toBe("self");

    const body1 = (await res1.json()) as {
      proposal: { id: string; state: string; ticket_id: string };
      launched: boolean;
      launch_origin: string;
      spawn_id: string;
    };
    expect(body1.launched).toBe(true);
    expect(body1.launch_origin).toBe("self");
    expect(body1.proposal.state).toBe("launched");
    expect(body1.proposal.ticket_id).toBeTruthy();

    // owner-task は web-instruction 券が作られている
    const ticket = await env.ownerTickets.findById(body1.proposal.ticket_id);
    expect(ticket?.issued_via).toBe("web-instruction");

    // 逐次の 3 回目も起動しない
    const res3 = await runReq();
    expect(res3.status).toBe(200);
    expect(spawns).toHaveLength(1);
    expect(((await res3.json()) as { replayed: boolean }).replayed).toBe(true);

    // Lictor からのセッション登録で metadata に launch_origin=self, owner_ticket_id, launch_proposal_id が焼かれる
    const registered = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-proposal-1",
        provider: "claude-code",
        repo_path: env.logsDir,
        host: "h",
        metadata: { concordia_spawn_id: body1.spawn_id },
      }),
    });
    expect(registered.status).toBe(200);
    const sessionMeta = ((await registered.json()) as { session: { metadata: Record<string, unknown> } }).session.metadata;
    expect(sessionMeta.launch_origin).toBe("self");
    expect(sessionMeta[OWNER_TICKET_ID_METADATA_KEY]).toBe(body1.proposal.ticket_id);
    expect(sessionMeta[LAUNCH_PROPOSAL_ID_METADATA_KEY]).toBe(proposal.id);

    // 券・提案の両方に launched_session_id が記録される
    expect((await env.ownerTickets.findById(body1.proposal.ticket_id))?.launched_session_id).toBe("sess-proposal-1");
    expect((await env.launchProposals.findById(proposal.id))?.launched_session_id).toBe("sess-proposal-1");

    // HTTP からの launch_proposal_id 直接書き込み・書き換えは 400 で拒否される
    const forgedStart = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-forged-lp",
        provider: "claude-code",
        repo_path: env.logsDir,
        host: "h",
        metadata: { [LAUNCH_PROPOSAL_ID_METADATA_KEY]: proposal.id },
      }),
    });
    expect(forgedStart.status).toBe(400);

    const forgedPatch = await env.app.request("/v1/sessions/sess-proposal-1", {
      method: "PATCH",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ metadata: { [LAUNCH_PROPOSAL_ID_METADATA_KEY]: "lp_forged" } }),
    });
    expect(forgedPatch.status).toBe(400);
  }, 30_000);

  it("受け入れ条件 4: 起動失敗時は 502 で launch_failed と理由を返し、GET でも launch_failed のまま保持される", async () => {
    const env = await makeTestApp({
      sessionSpawn: () => ({ ok: false, error: "terminal launch failed: access denied" }),
    });
    const { proposal } = await env.launchProposals.createOrFind({
      kind: "kaizen-fix",
      sourceKey: "api-fail-1",
      project: "Concordia",
      title: "起動失敗ケース",
      body: "詳細",
    });

    const failed = await env.app.request(`/v1/launch-proposals/${proposal.id}/run`, {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ stages: ["implement"], commander: "neon" }),
    });
    expect(failed.status).toBe(502);
    const failedBody = (await failed.json()) as {
      error: string;
      launched: boolean;
      proposal: { state: string; launch_error: string; ticket_id: string };
    };
    expect(failedBody.launched).toBe(false);
    expect(failedBody.error).toBe("terminal launch failed: access denied");
    expect(failedBody.proposal.state).toBe("launch_failed");
    expect(failedBody.proposal.launch_error).toBe("terminal launch failed: access denied");
    expect((await env.ownerTickets.findById(failedBody.proposal.ticket_id))?.issued_via).toBe("card-approval");

    const listed = await env.app.request("/v1/launch-proposals", { headers: TEST_ADMIN_HEADERS });
    expect(listed.status).toBe(200);
    const listBody = (await listed.json()) as { proposals: Array<{ id: string; state: string; launch_error: string }> };
    expect(listBody.proposals[0]).toMatchObject({
      id: proposal.id,
      state: "launch_failed",
      launch_error: "terminal launch failed: access denied",
    });
  }, 30_000);

  it("DB 障害時は 503 launch_proposal_unavailable を返す (CC-UL-INV-10)", async () => {
    const brokenStore: LaunchProposalsStore = {
      async runInTransaction() { throw new LaunchProposalUnavailableError(); },
      async createOrFind() { throw new LaunchProposalUnavailableError(); },
      async findById() { throw new LaunchProposalUnavailableError(); },
      async findBySourceKey() { throw new LaunchProposalUnavailableError(); },
      async list() { throw new LaunchProposalUnavailableError(); },
      async approveInTransaction() { throw new LaunchProposalUnavailableError(); },
      async markLaunched() { throw new LaunchProposalUnavailableError(); },
      async markLaunchFailed() { throw new LaunchProposalUnavailableError(); },
      async dismiss() { throw new LaunchProposalUnavailableError(); },
      async expirePending() { throw new LaunchProposalUnavailableError(); },
      async recordLaunchedSession() { throw new LaunchProposalUnavailableError(); },
    };
    const env = await makeTestApp({
      launchProposals: new LaunchProposalsService({
        store: brokenStore,
        launchPort: {
          async issueAndConsumeTicket() { throw new Error("unreachable"); },
          async launchCommanderWithTicket() { throw new Error("unreachable"); },
        },
      }),
    });

    const res = await env.app.request("/v1/launch-proposals", { headers: TEST_ADMIN_HEADERS });
    expect(res.status).toBe(503);
    expect(await res.json()).toEqual({ error: LAUNCH_PROPOSAL_UNAVAILABLE_ERROR });
  }, 30_000);
});
