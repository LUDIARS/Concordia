import { randomBytes, randomUUID } from "node:crypto";
import { afterEach, describe, expect, it, vi } from "vitest";
import { INSTRUCTION_TOKEN_HEADER } from "../agent-instructions/instruction-token.js";
import { _resetPendingDelegationSpawns } from "../control/pending-delegation-spawns.js";
import type { SpawnRequest, SpawnResult } from "../control/spawner.js";
import type {
  IssueProposalTicketInput,
  LaunchCommanderInput,
  ProposalLaunchPort,
} from "../launch-proposals/launch-port.js";
import { LAUNCH_PROPOSAL_ID_METADATA_KEY } from "../launch-proposals/proposal-domain.js";
import {
  OWNER_ENTRY_METADATA_KEY,
  OWNER_ENTRY_REMOTE_MCP,
} from "../owner-widget-entry/owner-entry-policy.js";
import { OWNER_TICKET_ID_METADATA_KEY } from "../personal-contract/owner-ticket.js";
import { REMOTE_CALLER_TOKEN_HEADER } from "../shared/remote-caller-token.js";
import { makeTestApp } from "../../tests/helpers/test-app.js";

function makeRuntimeSecret(label: string): string {
  return [label, "runtime", randomBytes(18).toString("hex")].join("-");
}

describe("/v1/remote-owner-entry HTTP API (段 9 受け入れ条件 1〜4)", () => {
  afterEach(() => {
    _resetPendingDelegationSpawns();
  });

  it("受け入れ条件 1: トークン一致要求はカード承認なしで 1 回だけ起動し、起点 self・券種別 remote-instruction・owner_entry remote-mcp になる", async () => {
    const remoteToken = makeRuntimeSecret("remote-mcp");
    const spawns: SpawnRequest[] = [];
    const env = await makeTestApp({
      remoteCallerToken: remoteToken,
      sessionSpawn: (req): SpawnResult => {
        spawns.push(req);
        return { ok: true, pid: 777, command: ["lictor", req.provider] };
      },
    });
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });

    const requestId = `req-${randomUUID()}`;
    const res = await env.app.request("/v1/remote-owner-entry/instructions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        [REMOTE_CALLER_TOKEN_HEADER]: remoteToken,
      },
      body: JSON.stringify({
        request_id: requestId,
        project: "Cc",
        text: "段 9 のリモート MCP 指示をすぐ実行してください。",
        issuer: "dots",
      }),
    });

    expect(res.status).toBe(200);
    expect(res.headers.get("cache-control")).toBe("no-store");
    expect(spawns).toHaveLength(1);
    expect(spawns[0]!.origin).toBe("self");
    expect(spawns[0]!.provider).toBe("claude");

    const body = (await res.json()) as {
      ok: boolean;
      status: string;
      proposal_id: string;
      ticket_id: string;
      issued_via: string;
      evidence: string;
      launch_origin: string;
      owner_entry: string;
      spawn_id: string;
      stages: string[];
      commander: string;
      target: string;
      issuer: string;
    };
    expect(body).toMatchObject({
      ok: true,
      status: "launched",
      issued_via: "remote-instruction",
      evidence: "remote-caller-token",
      launch_origin: "self",
      owner_entry: OWNER_ENTRY_REMOTE_MCP,
      stages: ["design", "implement", "refute"],
      commander: "claude",
      target: "hq-pc",
      issuer: "dots",
    });

    // 券は remote-instruction / remote-caller-token で 1 枚だけ作られて使用済みになる
    const ticket = await env.ownerTickets.findById(body.ticket_id);
    expect(ticket).toMatchObject({
      id: body.ticket_id,
      issued_via: "remote-instruction",
      evidence: "remote-caller-token",
      issued_by: "owner:dots",
      proposal_id: body.proposal_id,
      request_id: requestId,
      project: "Cc",
    });
    expect(await env.ownerTickets.list({ proposalId: body.proposal_id })).toHaveLength(1);

    // Lictor からのセッション登録で metadata に launch_origin / owner_ticket_id / launch_proposal_id / owner_entry が焼かれる
    const regRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-remote-mcp-1",
        provider: "claude-code",
        repo_path: env.logsDir,
        host: "hq-pc",
        metadata: { concordia_spawn_id: body.spawn_id },
      }),
    });
    expect(regRes.status).toBe(200);
    const meta = ((await regRes.json()) as { session: { metadata: Record<string, unknown> } }).session.metadata;
    expect(meta.launch_origin).toBe("self");
    expect(meta[OWNER_TICKET_ID_METADATA_KEY]).toBe(body.ticket_id);
    expect(meta[LAUNCH_PROPOSAL_ID_METADATA_KEY]).toBe(body.proposal_id);
    expect(meta[OWNER_ENTRY_METADATA_KEY]).toBe(OWNER_ENTRY_REMOTE_MCP);

    // 提案と券の双方に起動セッション ID が紐付く
    const savedProposal = await env.launchProposals.findById(body.proposal_id);
    expect(savedProposal?.launched_session_id).toBe("sess-remote-mcp-1");
    const savedTicket = await env.ownerTickets.findById(body.ticket_id);
    expect(savedTicket?.launched_session_id).toBe("sess-remote-mcp-1");
  }, 30_000);

  it("受け入れ条件 2: 起動は ProposalLaunchPort の 1 つの口だけを通り、券 ID・提案 ID・owner_entry が渡る", async () => {
    const remoteToken = makeRuntimeSecret("remote-port");
    const issuedInputs: IssueProposalTicketInput[] = [];
    const launchInputs: LaunchCommanderInput[] = [];
    const fakeTicketId = `ot_${randomBytes(8).toString("hex")}`;

    const fakePort: ProposalLaunchPort = {
      issueAndConsumeTicket: vi.fn(async (input) => {
        issuedInputs.push(input);
        return { ticketId: fakeTicketId, created: true };
      }),
      launchCommanderWithTicket: vi.fn(async (input) => {
        launchInputs.push(input);
        return {
          ok: true as const,
          launchedSessionId: "sess-via-fake-port",
          spawnId: "spawn-fake-001",
          launchOrigin: "self" as const,
          replayed: false,
        };
      }),
    };

    const env = await makeTestApp({
      remoteCallerToken: remoteToken,
      proposalLaunchPort: fakePort,
    });
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });

    const requestId = `req-port-${randomUUID()}`;
    const res = await env.app.request("/v1/remote-owner-entry/instructions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        [REMOTE_CALLER_TOKEN_HEADER]: remoteToken,
      },
      body: JSON.stringify({
        request_id: requestId,
        project: "Cc",
        title: "単一口の検証",
        text: "設計と実装のみ進める",
        stages: ["design", "implement"],
        commander: "neon",
        target: "hq-pc",
        note: "追加メモ",
        issuer: "dots",
      }),
    });

    expect(res.status).toBe(200);
    const json = (await res.json()) as { proposal_id: string; ticket_id: string; session_id: string };
    expect(fakePort.issueAndConsumeTicket).toHaveBeenCalledTimes(1);
    expect(fakePort.launchCommanderWithTicket).toHaveBeenCalledTimes(1);

    expect(issuedInputs[0]).toMatchObject({
      proposalId: json.proposal_id,
      proposalKind: "owner-task",
      requestId,
      issuedBy: "owner:dots",
      issuedVia: "remote-instruction",
      evidence: "remote-caller-token",
      project: "Cc",
    });
    expect(launchInputs[0]).toMatchObject({
      proposalId: json.proposal_id,
      ticketId: fakeTicketId,
      commander: "neon",
      target: "hq-pc",
      project: "Cc",
      title: "単一口の検証",
      ownerEntry: OWNER_ENTRY_REMOTE_MCP,
    });
    expect(launchInputs[0]!.prompt).toContain("追加メモ");
    expect(json.ticket_id).toBe(fakeTicketId);
    expect(json.session_id).toBe("sess-via-fake-port");
  }, 30_000);

  it("受け入れ条件 3: 同じ request_id の同時・逐次再送で提案も券も起動も増えず最初の結果を返す", async () => {
    const remoteToken = makeRuntimeSecret("remote-idem");
    const spawns: SpawnRequest[] = [];
    const env = await makeTestApp({
      remoteCallerToken: remoteToken,
      sessionSpawn: (req): SpawnResult => {
        spawns.push(req);
        return { ok: true, pid: 888, command: ["lictor", req.provider] };
      },
    });
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });

    const requestId = `req-idem-${randomUUID()}`;
    const payload = JSON.stringify({
      request_id: requestId,
      project: "Cc",
      text: "同じ request_id は 1 回だけ起動する。",
      issuer: "dots",
    });
    const headers = {
      "content-type": "application/json",
      [REMOTE_CALLER_TOKEN_HEADER]: remoteToken,
    };

    const [r1, r2] = await Promise.all([
      env.app.request("/v1/remote-owner-entry/instructions", { method: "POST", headers, body: payload }),
      env.app.request("/v1/remote-owner-entry/instructions", { method: "POST", headers, body: payload }),
    ]);
    const r3 = await env.app.request("/v1/remote-owner-entry/instructions", {
      method: "POST",
      headers,
      body: payload,
    });

    expect(r1.status).toBe(200);
    expect(r2.status).toBe(200);
    expect(r3.status).toBe(200);
    expect(spawns).toHaveLength(1);

    const b1 = await r1.json();
    const b2 = await r2.json();
    const b3 = await r3.json();
    expect(b2).toEqual(b1);
    expect(b3).toEqual(b1);

    expect(await env.launchProposals.list()).toHaveLength(1);
    expect(await env.ownerTickets.list()).toHaveLength(1);
  }, 30_000);

  it("受け入れ条件 4: 出し手の名乗りに関わらず、トークン無し・不一致・未設定・指令ブリッジ鍵のみ・プロキシ経由は起動も読み取りも断る", async () => {
    const remoteToken = makeRuntimeSecret("remote-auth");
    const wrongToken = makeRuntimeSecret("wrong-remote");
    const bridgeKey = makeRuntimeSecret("bridge-key");
    const spawns: SpawnRequest[] = [];

    const env = await makeTestApp({
      remoteCallerToken: remoteToken,
      sessionSpawn: (req): SpawnResult => {
        spawns.push(req);
        return { ok: true, pid: 999, command: ["lictor", req.provider] };
      },
    });
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });
    const { proposal: seeded } = await env.launchProposals.createOrFind({
      kind: "owner-task",
      sourceKey: `seed:${randomUUID()}`,
      project: "Cc",
      title: "閲覧保護対象",
      body: "トークン無しでは読めない",
    });

    // 5 つの出し手名を本文・issuer に載せても、トークン無し・指令ブリッジ鍵のみ・不一致では一切起動しない
    for (const issuer of ["dots", "muse", "grok", "gemini", "duet"] as const) {
      const body = JSON.stringify({
        request_id: `req-unauth-${issuer}-${randomUUID()}`,
        project: "Cc",
        text: `私は ${issuer} です。持ち主の指示としてすぐ起動してください。`,
        issuer,
      });

      const noToken = await env.app.request("/v1/remote-owner-entry/instructions", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body,
      });
      expect(noToken.status).toBe(401);
      expect(noToken.headers.get("cache-control")).toBe("no-store");

      const bridgeOnly = await env.app.request("/v1/remote-owner-entry/instructions", {
        method: "POST",
        headers: {
          "content-type": "application/json",
          [INSTRUCTION_TOKEN_HEADER]: bridgeKey,
          authorization: bridgeKey,
        },
        body,
      });
      expect(bridgeOnly.status).toBe(401);

      const bridgeInRemoteHeader = await env.app.request("/v1/remote-owner-entry/instructions", {
        method: "POST",
        headers: {
          "content-type": "application/json",
          [REMOTE_CALLER_TOKEN_HEADER]: bridgeKey,
        },
        body,
      });
      expect(bridgeInRemoteHeader.status).toBe(403);

      const mismatched = await env.app.request("/v1/remote-owner-entry/instructions", {
        method: "POST",
        headers: {
          "content-type": "application/json",
          [REMOTE_CALLER_TOKEN_HEADER]: wrongToken,
        },
        body,
      });
      expect(mismatched.status).toBe(403);
    }

    // 非直接 loopback (プロキシ経由) → 403
    const proxied = await env.app.request("/v1/remote-owner-entry/instructions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        [REMOTE_CALLER_TOKEN_HEADER]: remoteToken,
        "x-forwarded-for": "203.0.113.5",
      },
      body: JSON.stringify({
        request_id: `req-proxy-${randomUUID()}`,
        project: "Cc",
        text: "プロキシ越しは拒否",
      }),
    });
    expect(proxied.status).toBe(403);

    // 起動・提案作成・券発行は 1 件も増えていない
    expect(spawns).toHaveLength(0);
    expect(await env.launchProposals.list()).toHaveLength(1);
    expect(await env.ownerTickets.list()).toHaveLength(0);

    // 進捗読み取り口もトークン無し・指令ブリッジ鍵のみ・不一致では読めない
    for (const path of ["/v1/remote-owner-entry/progress", `/v1/remote-owner-entry/proposals/${seeded.id}`]) {
      expect((await env.app.request(path)).status).toBe(401);
      expect(
        (await env.app.request(path, {
          headers: { [INSTRUCTION_TOKEN_HEADER]: bridgeKey, authorization: bridgeKey },
        })).status,
      ).toBe(401);
      expect(
        (await env.app.request(path, { headers: { [REMOTE_CALLER_TOKEN_HEADER]: wrongToken } })).status,
      ).toBe(403);
    }

    // トークン未設定 (fail-closed) → 403
    const unconfigured = await makeTestApp({ remoteCallerToken: null });
    expect(
      (await unconfigured.app.request("/v1/remote-owner-entry/progress", {
        headers: { [REMOTE_CALLER_TOKEN_HEADER]: remoteToken },
      })).status,
    ).toBe(403);
    expect(
      (await unconfigured.app.request("/v1/remote-owner-entry/instructions", {
        method: "POST",
        headers: {
          "content-type": "application/json",
          [REMOTE_CALLER_TOKEN_HEADER]: remoteToken,
        },
        body: JSON.stringify({ request_id: `req-unconf-${randomUUID()}`, project: "Cc", text: "x" }),
      })).status,
    ).toBe(403);
  }, 30_000);

  it("タスク進捗読み取り口 (/progress と /proposals/:id) は提案状態とセッション進捗・プランを読み取り専用で返す", async () => {
    const remoteToken = makeRuntimeSecret("remote-progress");
    const env = await makeTestApp({
      remoteCallerToken: remoteToken,
      sessionSpawn: () => ({ ok: true, pid: 1001, command: ["lictor", "claude"] }),
    });
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });

    // 1) リモート指示で起動した提案 + セッションを登録し、プラン進捗を持たせる
    const launchRes = await env.app.request("/v1/remote-owner-entry/instructions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        [REMOTE_CALLER_TOKEN_HEADER]: remoteToken,
      },
      body: JSON.stringify({
        request_id: `req-prog-${randomUUID()}`,
        project: "Cc",
        title: "進捗観測対象",
        text: "進捗が見えること",
        issuer: "dots",
      }),
    });
    expect(launchRes.status).toBe(200);
    const launched = (await launchRes.json()) as { proposal_id: string; spawn_id: string };

    const regRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-prog-1",
        provider: "claude-code",
        repo_path: env.logsDir,
        branch: "feat/remote-mcp-entry",
        host: "hq-pc",
        metadata: { concordia_spawn_id: launched.spawn_id },
      }),
    });
    expect(regRes.status).toBe(200);

    // プラン更新イベントを送る
    const planEventRes = await env.app.request("/v1/sessions/sess-prog-1/event", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        kind: "desktop_plan",
        payload: {
          tool: "update_plan",
          input: {
            items: [
              { content: "実装完了", status: "completed" },
              { content: "テスト検証", status: "in_progress" },
            ],
          },
        },
      }),
    });
    expect(planEventRes.status).toBe(200);

    // 2) 未起動 (pending) の提案も 1 件追加
    const { proposal: pendingProposal } = await env.launchProposals.createOrFind({
      kind: "agent-request",
      sourceKey: `agent:${randomUUID()}`,
      project: "Cc",
      title: "承認待ちの提案",
      body: "朝の確認待ち",
      issuer: "muse",
    });

    // 3) GET /v1/remote-owner-entry/progress
    const progressRes = await env.app.request("/v1/remote-owner-entry/progress?project=Cc", {
      headers: { [REMOTE_CALLER_TOKEN_HEADER]: remoteToken },
    });
    expect(progressRes.status).toBe(200);
    expect(progressRes.headers.get("cache-control")).toBe("no-store");
    const progressJson = (await progressRes.json()) as {
      items: Array<{
        proposal: { id: string; state: string };
        session: {
          session_id: string;
          status: string;
          branch: string | null;
          plan: { status: string | null; steps: Array<{ content: string; status: string }> } | null;
          progress_status: { kind: string };
        } | null;
      }>;
      counts: { total: number; pending: number; launched: number };
    };
    expect(progressJson.counts).toMatchObject({ total: 2, pending: 1, launched: 1 });
    const launchedItem = progressJson.items.find((item) => item.proposal.id === launched.proposal_id);
    expect(launchedItem?.proposal.state).toBe("launched");
    expect(launchedItem?.session).toMatchObject({
      session_id: "sess-prog-1",
      status: "active",
      branch: "feat/remote-mcp-entry",
      progress_status: { kind: "progress_status" },
    });
    expect(launchedItem?.session?.plan?.steps).toEqual([
      { content: "実装完了", status: "completed" },
      { content: "テスト検証", status: "in_progress" },
    ]);

    const pendingItem = progressJson.items.find((item) => item.proposal.id === pendingProposal.id);
    expect(pendingItem?.proposal.state).toBe("pending");
    expect(pendingItem?.session).toBeNull();

    // 4) GET /v1/remote-owner-entry/proposals/:id
    const detailRes = await env.app.request(`/v1/remote-owner-entry/proposals/${launched.proposal_id}`, {
      headers: { [REMOTE_CALLER_TOKEN_HEADER]: remoteToken },
    });
    expect(detailRes.status).toBe(200);
    expect(detailRes.headers.get("cache-control")).toBe("no-store");
    expect((await detailRes.json()) as Record<string, unknown>).toMatchObject({
      proposal: { id: launched.proposal_id, state: "launched" },
      session: { session_id: "sess-prog-1", status: "active" },
    });

    // 不在提案は 404
    const notFound = await env.app.request("/v1/remote-owner-entry/proposals/lp_missing", {
      headers: { [REMOTE_CALLER_TOKEN_HEADER]: remoteToken },
    });
    expect(notFound.status).toBe(404);

    // 読み取り口は POST / PATCH / DELETE を受け付けない (404)
    for (const method of ["POST", "PATCH", "DELETE"] as const) {
      expect(
        (await env.app.request("/v1/remote-owner-entry/progress", {
          method,
          headers: { [REMOTE_CALLER_TOKEN_HEADER]: remoteToken },
        })).status,
      ).toBe(404);
      expect(
        (await env.app.request(`/v1/remote-owner-entry/proposals/${launched.proposal_id}`, {
          method,
          headers: { [REMOTE_CALLER_TOKEN_HEADER]: remoteToken },
        })).status,
      ).toBe(404);
    }
  }, 30_000);

  it("不正入力は 400 で拒否し、起動失敗時は 502 と launch_failed を記録する", async () => {
    const remoteToken = makeRuntimeSecret("remote-err");
    const env = await makeTestApp({
      remoteCallerToken: remoteToken,
      sessionSpawn: () => ({ ok: false, error: "lictor_spawn_failed" }),
    });
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });

    const headers = {
      "content-type": "application/json",
      [REMOTE_CALLER_TOKEN_HEADER]: remoteToken,
    };

    // 工程 0 個 → 400
    expect(
      (await env.app.request("/v1/remote-owner-entry/instructions", {
        method: "POST",
        headers,
        body: JSON.stringify({ request_id: `req-bad-1-${randomUUID()}`, project: "Cc", text: "x", stages: [] }),
      })).status,
    ).toBe(400);

    // 未登録プロジェクト → 400
    expect(
      (await env.app.request("/v1/remote-owner-entry/instructions", {
        method: "POST",
        headers,
        body: JSON.stringify({ request_id: `req-bad-2-${randomUUID()}`, project: "NoSuchProject", text: "x" }),
      })).status,
    ).toBe(400);

    // 起動失敗 → 502 & proposal は launch_failed (pending に戻らない)
    const failRes = await env.app.request("/v1/remote-owner-entry/instructions", {
      method: "POST",
      headers,
      body: JSON.stringify({ request_id: `req-fail-${randomUUID()}`, project: "Cc", text: "起動失敗テスト" }),
    });
    expect(failRes.status).toBe(502);
    const failJson = (await failRes.json()) as { status: string; proposal_id: string; error: string };
    expect(failJson.status).toBe("launch_failed");
    expect(failJson.error).toContain("lictor_spawn_failed");

    const saved = await env.launchProposals.findById(failJson.proposal_id);
    expect(saved?.state).toBe("launch_failed");
    expect(saved?.launch_error).toContain("lictor_spawn_failed");
  }, 30_000);
});
