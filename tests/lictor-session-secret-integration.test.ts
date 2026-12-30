/**
 * Concordia ↔ Lictor 連携の再現テスト (段 6: 鎖の根元を塞ぐ)。
 *
 * 1. 登録 (POST /v1/sessions): session_secret の 1 回限り発行・SHA-256 ハッシュ保護・x-concordia-owner-stamp 検証
 * 2. inject (POST /v1/sessions/:id/inject): 登録済みセッションへの指示配信と WS 受信
 * 3. 起動時の env (buildSessionSpawnEnvironment / buildSpawnEnvDelta / takeOwnerStampTokenFromEnv):
 *    本人の端末印・セッション秘密等の秘密が子プロセス env に漏れないこと
 * 4. セッションのイベント (POST /v1/sessions/:id/event & GET /v1/sessions/:id):
 *    イベント記録と取得、および応答・イベントに秘密やハッシュが漏れないこと
 * 5. WebSocket 接続 (attachWsServer + ws client):
 *    セッションの接続・hello 受信・inject 配信・enrollment 検証
 * 6. 強制 ON / OFF 切替 (AdminState.setEnforceSessionSecret):
 *    登録で受け取った session_secret を使った委託・クラウド投入・タスク作成の一貫動作
 */

import { createServer, type Server as HttpServer } from "node:http";
import type { AddressInfo } from "node:net";
import { randomBytes, randomUUID } from "node:crypto";
import { WebSocket } from "ws";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { Hono } from "hono";
import {
  makeTestApp,
  TEST_ADMIN_HEADERS,
  TEST_OWNER_STAMP_HEADERS,
  TEST_OWNER_STAMP_TOKEN,
} from "./helpers/test-app.js";
import { attachWsServer } from "../src/api/ws.js";
import {
  _resetPendingDelegationSpawns,
  recordPendingDelegationSpawn,
} from "../src/control/pending-delegation-spawns.js";
import {
  buildSessionSpawnEnvironment,
  buildSpawnEnvDelta,
} from "../src/control/spawner.js";
import {
  hashSessionSecret,
  OWNER_STAMP_VERIFIED_METADATA_KEY,
  SESSION_SECRET_ENV,
  SESSION_SECRET_HASH_METADATA_KEY,
  SESSION_SECRET_HEADER,
  SESSION_SECRET_INVALID_ERROR,
} from "../src/personal-contract/session-secret.js";
import {
  OWNER_STAMP_TOKEN_ENV,
  OWNER_STAMP_TOKEN_HEADER,
  takeOwnerStampTokenFromEnv,
} from "../src/shared/owner-stamp-token.js";
import { REMOTE_CALLER_TOKEN_ENV } from "../src/shared/remote-caller-token.js";
import { TENDENTIA_CALLER_TOKEN_ENV } from "../src/shared/tendentia-caller-token.js";
import { WIDGET_CALLER_TOKEN_ENV } from "../src/shared/widget-caller-token.js";
import { PERSONAL_CONTRACT_REFUSED, personalContractDelegationGate } from "../src/personal-contract/launch-origin.js";
import { DelegationService } from "../src/delegation/service.js";
import { delegationRouter } from "../src/api/delegation.js";
import { cloudWorkRouter } from "../src/api/cloud-work.js";
import type { CloudWorkRuntime } from "../src/cloud-work/runtime-service.js";
import { registerActioTaskRoutes } from "../src/api/taskflow-actio.js";
import type { TaskStore } from "../src/taskflow/store.js";
import type { TaskDocument } from "../src/taskflow/types.js";

function runtimeSecret(bytes = 24): string {
  return randomBytes(bytes).toString("hex");
}

function listenServer(server: HttpServer): Promise<number> {
  return new Promise((resolve, reject) => {
    server.once("error", reject);
    server.listen(0, "127.0.0.1", () => {
      const addr = server.address() as AddressInfo;
      resolve(addr.port);
    });
  });
}

function openWs(url: string): Promise<{ ws: WebSocket; firstMessage: string }> {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url);
    const timer = setTimeout(() => {
      ws.terminate();
      reject(new Error(`ws open/hello timed out: ${url}`));
    }, 5000);
    ws.once("error", (err) => {
      clearTimeout(timer);
      reject(err);
    });
    ws.once("message", (data) => {
      clearTimeout(timer);
      resolve({ ws, firstMessage: data.toString() });
    });
  });
}

function nextWsMessage(ws: WebSocket, predicate?: (parsed: Record<string, unknown>) => boolean): Promise<Record<string, unknown>> {
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error("ws message timed out")), 5000);
    const onMessage = (raw: WebSocket.RawData) => {
      const parsed = JSON.parse(raw.toString()) as Record<string, unknown>;
      if (!predicate || predicate(parsed)) {
        clearTimeout(timer);
        ws.off("message", onMessage);
        resolve(parsed);
      }
    };
    ws.on("message", onMessage);
  });
}

function waitWsClose(url: string): Promise<number> {
  return new Promise((resolve, reject) => {
    const ws = new WebSocket(url);
    const timer = setTimeout(() => {
      ws.terminate();
      reject(new Error("ws close timed out"));
    }, 5000);
    ws.once("close", (code) => {
      clearTimeout(timer);
      resolve(code);
    });
    ws.once("error", () => {
      // close follows error on rejected connections
    });
  });
}

beforeEach(() => {
  _resetPendingDelegationSpawns();
});

describe("Concordia ↔ Lictor 連携再現テスト (段 6: セッション秘密・本人の端末印)", () => {
  it("登録: 直接端末セッションが有効な本人の印で登録すると session_secret を 1 回だけ返し、ハッシュと launch_origin=self を保護保存する", async () => {
    const env = await makeTestApp();

    const registerRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        ...TEST_OWNER_STAMP_HEADERS,
      },
      body: JSON.stringify({
        id: "lictor-direct-stamped",
        provider: "claude-code",
        repo_path: "E:/Document/Ars/Concordia",
        branch: "main",
        host: "hq-pc",
      }),
    });

    expect(registerRes.status).toBe(200);
    const body = (await registerRes.json()) as {
      session: { id: string; metadata: Record<string, unknown> };
      session_secret?: string;
    };

    // 1. 32 バイト乱数 (64 文字 hex) の session_secret が 1 回だけ返る
    expect(body.session_secret).toMatch(/^[0-9a-f]{64}$/);
    const issuedSecret = body.session_secret!;
    const expectedHash = hashSessionSecret(issuedSecret);

    // 2. 本人の印により launch_origin="self" と owner_stamp_verified=true が焼かれ、ハッシュは応答に漏れない
    expect(body.session.metadata).toMatchObject({
      launch_origin: "self",
      [OWNER_STAMP_VERIFIED_METADATA_KEY]: true,
    });
    expect(SESSION_SECRET_HASH_METADATA_KEY in body.session.metadata).toBe(false);
    expect(JSON.stringify(body.session)).not.toContain(issuedSecret);
    expect(JSON.stringify(body.session)).not.toContain(expectedHash);

    // 3. DB 生行には平文ではなく SHA-256 ハッシュのみ保存される
    const stored = await env.repo.findSession("lictor-direct-stamped");
    expect(stored?.metadata).toBeTruthy();
    const storedMeta = JSON.parse(stored!.metadata!) as Record<string, unknown>;
    expect(storedMeta[SESSION_SECRET_HASH_METADATA_KEY]).toBe(expectedHash);
    expect(stored!.metadata).not.toContain(issuedSecret);

    // 4. GET /v1/sessions/:id および再登録 POST /v1/sessions では秘密もハッシュも返らない
    const getRes = await env.app.request("/v1/sessions/lictor-direct-stamped");
    expect(getRes.status).toBe(200);
    const getText = await getRes.text();
    expect(getText).not.toContain(issuedSecret);
    expect(getText).not.toContain(expectedHash);

    const reRegisterRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        ...TEST_OWNER_STAMP_HEADERS,
      },
      body: JSON.stringify({
        id: "lictor-direct-stamped",
        provider: "claude-code",
        repo_path: "E:/Document/Ars/Concordia",
        branch: "main",
        host: "hq-pc",
      }),
    });
    expect(reRegisterRes.status).toBe(200);
    const reBody = (await reRegisterRes.json()) as { session_secret?: string };
    expect(reBody.session_secret).toBeUndefined();
  });

  it("登録: Cc spawn 由来の launchOrigin を持つセッションは本人の印を添えても self に昇格しない", async () => {
    const env = await makeTestApp();
    const spawnId = `spawn-${randomUUID()}`;
    recordPendingDelegationSpawn({
      cwd: "E:/Document/Ars/Concordia",
      spawnId,
      callName: "test-auto",
      launchOrigin: "self-automation",
    });

    const res = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        ...TEST_OWNER_STAMP_HEADERS,
      },
      body: JSON.stringify({
        id: "lictor-spawned-auto",
        provider: "codex-cli",
        repo_path: "E:/Document/Ars/Concordia",
        host: "hq-pc",
        metadata: { concordia_spawn_id: spawnId },
      }),
    });
    expect(res.status).toBe(200);
    const body = (await res.json()) as {
      session: { metadata: Record<string, unknown> };
      session_secret?: string;
    };
    expect(body.session_secret).toMatch(/^[0-9a-f]{64}$/);
    expect(body.session.metadata.launch_origin).toBe("self-automation");
    expect(body.session.metadata[OWNER_STAMP_VERIFIED_METADATA_KEY]).toBeUndefined();
  });

  it("登録: 外部からの session_secret_hash / owner_stamp_verified 書き込みは 400 で拒否される", async () => {
    const env = await makeTestApp();
    const fakeHash = hashSessionSecret(runtimeSecret());
    const res1 = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "lictor-forged-hash",
        provider: "claude-code",
        repo_path: "E:/Document/Ars/Concordia",
        host: "hq-pc",
        metadata: { [SESSION_SECRET_HASH_METADATA_KEY]: fakeHash },
      }),
    });
    expect(res1.status).toBe(400);

    const res2 = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "lictor-forged-stamp",
        provider: "claude-code",
        repo_path: "E:/Document/Ars/Concordia",
        host: "hq-pc",
        metadata: { [OWNER_STAMP_VERIFIED_METADATA_KEY]: true },
      }),
    });
    expect(res2.status).toBe(400);
  });

  it("起動時の env: 本人の端末印・セッション秘密・呼び出し元トークンは子プロセス env に漏れない", () => {
    const ownerStamp = runtimeSecret();
    const sessionSecret = runtimeSecret();
    const widgetToken = runtimeSecret();
    const remoteToken = runtimeSecret();

    // 起動時に env から取り出して消す動作
    const bootEnv: NodeJS.ProcessEnv = {
      [OWNER_STAMP_TOKEN_ENV]: ownerStamp,
      PATH: "C:/bin",
    };
    expect(takeOwnerStampTokenFromEnv(bootEnv)).toBe(ownerStamp);
    expect(bootEnv[OWNER_STAMP_TOKEN_ENV]).toBeUndefined();

    // 万一親 env や req.env に残っていても、子セッション起動 env / Terminal.app delta から除去される
    const leakedInherited: NodeJS.ProcessEnv = {
      [OWNER_STAMP_TOKEN_ENV]: ownerStamp,
      concordia_owner_stamp: ownerStamp,
      [SESSION_SECRET_ENV]: sessionSecret,
      [WIDGET_CALLER_TOKEN_ENV]: widgetToken,
      [REMOTE_CALLER_TOKEN_ENV]: remoteToken,
      concordia_tendentia_token: "inherited-tendentia-token",
      CONCORDIA_HOST: "127.0.0.1",
    };
    const req = {
      provider: "claude" as const,
      origin: "self" as const,
      cwd: "E:/Document/Ars/Concordia",
      env: {
        [OWNER_STAMP_TOKEN_ENV]: ownerStamp,
        [SESSION_SECRET_ENV]: sessionSecret,
        [WIDGET_CALLER_TOKEN_ENV]: widgetToken,
        [REMOTE_CALLER_TOKEN_ENV]: remoteToken,
        [TENDENTIA_CALLER_TOKEN_ENV]: "requested-tendentia-token",
        CONCORDIA_DELEGATION_CALL_NAME: "neon",
      },
    };

    const childEnv = buildSessionSpawnEnvironment(req, leakedInherited, "spawn-test-1");
    for (const value of Object.values(childEnv)) {
      expect(value).not.toBe(ownerStamp);
      expect(value).not.toBe(sessionSecret);
      expect(value).not.toBe(widgetToken);
      expect(value).not.toBe(remoteToken);
    }
    expect(childEnv[OWNER_STAMP_TOKEN_ENV]).toBeUndefined();
    expect(childEnv.concordia_owner_stamp).toBeUndefined();
    expect(childEnv[SESSION_SECRET_ENV]).toBeUndefined();
    expect(childEnv[WIDGET_CALLER_TOKEN_ENV]).toBeUndefined();
    expect(childEnv[REMOTE_CALLER_TOKEN_ENV]).toBeUndefined();
    expect(Object.keys(childEnv).filter((key) => key.toUpperCase() === TENDENTIA_CALLER_TOKEN_ENV)).toEqual([]);
    expect(childEnv.CONCORDIA_DELEGATION_CALL_NAME).toBe("neon");

    const macDelta = buildSpawnEnvDelta(req, "spawn-test-1", leakedInherited);
    expect(macDelta[OWNER_STAMP_TOKEN_ENV]).toBeUndefined();
    expect(macDelta[SESSION_SECRET_ENV]).toBeUndefined();
    expect(macDelta[WIDGET_CALLER_TOKEN_ENV]).toBeUndefined();
    expect(macDelta[REMOTE_CALLER_TOKEN_ENV]).toBeUndefined();
    expect(macDelta[TENDENTIA_CALLER_TOKEN_ENV]).toBeUndefined();
  });

  it("WebSocket 接続・inject・セッションイベント: Lictor セッション登録から WS 接続・イベント送信・inject 受信まで一連で動作する", async () => {
    const env = await makeTestApp();
    const spawnId = `enroll-${randomUUID()}`;
    recordPendingDelegationSpawn({
      cwd: "E:/Document/Ars/Concordia",
      spawnId,
      callName: "test-ws",
      launchOrigin: "self",
    });

    // 1. Cc-spawned セッションを登録
    const regRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "lictor-ws-session",
        provider: "claude-code",
        repo_path: "E:/Document/Ars/Concordia",
        branch: "feat/session-secret-owner-stamp",
        host: "hq-pc",
        metadata: { concordia_spawn_id: spawnId },
      }),
    });
    expect(regRes.status).toBe(200);
    const regJson = (await regRes.json()) as { session_secret?: string };
    expect(regJson.session_secret).toMatch(/^[0-9a-f]{64}$/);

    // 2. 実 HTTP サーバに WS サーバを接続
    const httpServer = createServer();
    const wsHandle = attachWsServer(httpServer, "/ws", env.repo);
    const port = await listenServer(httpServer);

    let wsClient: WebSocket | null = null;
    try {
      // 不正な enrollment は 1008 で拒否
      const rejectedCode = await waitWsClose(`ws://127.0.0.1:${port}/ws?session=lictor-ws-session&enrollment=wrong-enroll`);
      expect(rejectedCode).toBe(1008);

      // 正しい enrollment で接続し hello を受信
      const opened = await openWs(`ws://127.0.0.1:${port}/ws?session=lictor-ws-session&enrollment=${encodeURIComponent(spawnId)}`);
      wsClient = opened.ws;
      expect(JSON.parse(opened.firstMessage)).toMatchObject({ v: 1, type: "hello" });

      // 3. セッションイベントを送信し、履歴に記録されること & 秘密ハッシュが漏れないこと
      const eventRes = await env.app.request("/v1/sessions/lictor-ws-session/event", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({
          kind: "prompt",
          payload: { summary: "段 6 の検証を進める" },
        }),
      });
      expect(eventRes.status).toBe(200);

      const detailRes = await env.app.request("/v1/sessions/lictor-ws-session");
      expect(detailRes.status).toBe(200);
      const detail = (await detailRes.json()) as {
        session: { metadata: Record<string, unknown> };
        events: Array<{ kind: string; payload: Record<string, unknown> }>;
      };
      expect(detail.events).toContainEqual(expect.objectContaining({
        kind: "prompt",
        payload: expect.objectContaining({ summary: "段 6 の検証を進める" }),
      }));
      expect(SESSION_SECRET_HASH_METADATA_KEY in detail.session.metadata).toBe(false);

      // 4. inject を送り、接続中の Lictor WS クライアントが session.inject を受信すること
      const injectReceived = nextWsMessage(
        wsClient,
        (msg) => msg.type === "session.inject" && msg.target_session_id === "lictor-ws-session",
      );
      const injectRes = await env.app.request("/v1/sessions/lictor-ws-session/inject", {
        method: "POST",
        headers: {
          "content-type": "application/json",
          ...TEST_ADMIN_HEADERS,
        },
        body: JSON.stringify({ text: "そのまま進めて", source: "webui" }),
      });
      expect(injectRes.status).toBe(200);

      const delivered = await injectReceived;
      expect(delivered).toMatchObject({
        v: 1,
        type: "session.inject",
        target_session_id: "lictor-ws-session",
        text: "そのまま進めて",
        source: "webui",
      });
    } finally {
      wsClient?.terminate();
      wsHandle.close();
      await new Promise<void>((resolve) => httpServer.close(() => resolve()));
    }
  });

  it("強制 ON / OFF 切替: 登録時の session_secret と本人印が委託・クラウド投入・タスク作成で一貫して検証される", async () => {
    const env = await makeTestApp({ ownerStampToken: TEST_OWNER_STAMP_TOKEN });

    // 既定は強制 OFF
    expect(env.adminState.getEnforceSessionSecret()).toBe(false);

    // 1. 本人の印付き直接端末セッションを登録
    const stampedRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        [OWNER_STAMP_TOKEN_HEADER]: TEST_OWNER_STAMP_TOKEN,
      },
      body: JSON.stringify({
        id: "lictor-owner-terminal",
        provider: "claude-code",
        repo_path: "E:/Document/Ars/Concordia",
        host: "hq-pc",
      }),
    });
    expect(stampedRes.status).toBe(200);
    const stampedSecret = ((await stampedRes.json()) as { session_secret: string }).session_secret;

    // 2. 本人の印なし直接端末セッションを登録 (launch_origin 記録なし)
    const unstampedRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "lictor-unstamped-terminal",
        provider: "claude-code",
        repo_path: "E:/Document/Ars/Concordia",
        host: "hq-pc",
      }),
    });
    expect(unstampedRes.status).toBe(200);
    const unstampedSecret = ((await unstampedRes.json()) as { session_secret: string }).session_secret;

    // テスト用の委託・クラウド・タスクルータを AdminState.getEnforceSessionSecret に接続
    const spawned: unknown[] = [];
    const delegationService = new DelegationService({
      refuseLaunch: personalContractDelegationGate,
      repo: env.delegation,
      promptsDir: env.logsDir,
      spawn: (req) => {
        spawned.push(req);
        return { ok: true, pid: 100, command: [] };
      },
    });
    await env.delegation.createTemplate({
      call_name: "echo-sec",
      title: "echo-sec",
      target_provider: "claude",
      prompt_template: "${msg}",
    });

    const cloudSubmit = vi.fn(async () => ({ state: "submitted" }));
    const taskCreate = vi.fn(async (): Promise<TaskDocument> => ({
      path: "actio:task-sec-1",
      repoPath: "E:/Document/Ars/Concordia",
      title: "t",
      body: "b",
      frontmatter: { task: "task-sec-1", project: "Concordia", kind: "実装", created: "2026-12-20", memory_links: [] },
      runtime: {
        status: "pending", subsidiary_id: null, source_session: null, assignee: null, owner: null,
        delegation_run_id: null, pr_number: null, memoria_task_id: null, actio_task_id: "task-sec-1",
        memoria_registration_state: "idle",
      },
    }));

    const router = new Hono();
    router.route("/v1/delegation", delegationRouter({
      repo: env.delegation,
      service: delegationService,
      sessions: env.repo,
      enforceSessionSecret: () => env.adminState.getEnforceSessionSecret(),
    }));
    router.route("/v1/delegation/cloud", cloudWorkRouter({
      sessions: env.repo,
      runtime: { submit: cloudSubmit } as unknown as CloudWorkRuntime,
      repositoryKey: async (p) => p,
      enforceSessionSecret: () => env.adminState.getEnforceSessionSecret(),
    }));
    const taskflowApp = new Hono();
    registerActioTaskRoutes(taskflowApp, {
      store: { create: taskCreate } as unknown as TaskStore,
      sessions: env.repo,
      state: env.taskflowState,
      enforceSessionSecret: () => env.adminState.getEnforceSessionSecret(),
    });
    router.route("/v1/taskflow", taskflowApp);

    const cloudBody = {
      session_id: "lictor-owner-terminal",
      attemptId: "attempt-sec-1",
      targetId: "target-1",
      taskReference: "actio:task-sec-1",
      instruction: "run",
      computeReason: "reason",
      llmReason: "reason",
      gpuRequired: false,
    };
    const taskBody = {
      session_id: "lictor-owner-terminal",
      request_id: randomUUID(),
      title: "タスク",
      body: "本文",
    };

    // 強制 ON へ切替
    await env.adminState.setEnforceSessionSecret(true);
    expect(env.adminState.getEnforceSessionSecret()).toBe(true);

    // 委託: 秘密無しは拒否
    const noSecretDel = await router.request("/v1/delegation/invoke", {
      method: "POST",
      headers: { "content-type": "application/json", "x-concordia-session-id": "lictor-owner-terminal" },
      body: JSON.stringify({ call_name: "echo-sec", args: { msg: "a" }, spawn: true }),
    });
    expect(noSecretDel.status).toBe(400);
    expect(((await noSecretDel.json()) as { error: string }).error).toContain(PERSONAL_CONTRACT_REFUSED);

    // 委託: 別セッションの秘密は拒否
    const otherSecretDel = await router.request("/v1/delegation/invoke", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        "x-concordia-session-id": "lictor-owner-terminal",
        [SESSION_SECRET_HEADER]: unstampedSecret,
      },
      body: JSON.stringify({ call_name: "echo-sec", args: { msg: "a" }, spawn: true }),
    });
    expect(otherSecretDel.status).toBe(400);

    // 委託: 印なし直接セッションは自分の正しい秘密を添えても launch_origin 記録なしのため拒否
    const unstampedDel = await router.request("/v1/delegation/invoke", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        "x-concordia-session-id": "lictor-unstamped-terminal",
        [SESSION_SECRET_HEADER]: unstampedSecret,
      },
      body: JSON.stringify({ call_name: "echo-sec", args: { msg: "a" }, spawn: true }),
    });
    expect(unstampedDel.status).toBe(400);
    expect(spawned).toHaveLength(0);

    // 委託: 印付き直接セッション + 一致する秘密は通る
    const okDel = await router.request("/v1/delegation/invoke", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        "x-concordia-session-id": "lictor-owner-terminal",
        [SESSION_SECRET_HEADER]: stampedSecret,
      },
      body: JSON.stringify({ call_name: "echo-sec", args: { msg: "a" }, spawn: true }),
    });
    expect(okDel.status).toBeLessThan(300);
    expect(spawned).toHaveLength(1);

    // クラウド投入: 秘密無し・不一致は 403、秘密一致は 202
    const badCloud = await router.request("/v1/delegation/cloud/runs", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify(cloudBody),
    });
    expect(badCloud.status).toBe(403);
    expect(await badCloud.json()).toEqual({ error: SESSION_SECRET_INVALID_ERROR });
    expect(cloudSubmit).not.toHaveBeenCalled();

    const okCloud = await router.request("/v1/delegation/cloud/runs", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: stampedSecret },
      body: JSON.stringify(cloudBody),
    });
    expect(okCloud.status).toBe(202);
    expect(cloudSubmit).toHaveBeenCalledOnce();

    // タスク作成: 秘密無しは 403、秘密一致は 201
    const badTask = await router.request("/v1/taskflow/tasks", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify(taskBody),
    });
    expect(badTask.status).toBe(403);
    expect(await badTask.json()).toEqual({ error: SESSION_SECRET_INVALID_ERROR });
    expect(taskCreate).not.toHaveBeenCalled();

    const okTask = await router.request("/v1/taskflow/tasks", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: stampedSecret },
      body: JSON.stringify(taskBody),
    });
    expect(okTask.status).toBe(201);
    expect(taskCreate).toHaveBeenCalledOnce();

    // 強制 OFF に戻すと印なしセッション・秘密無しでも従来どおり動く
    await env.adminState.setEnforceSessionSecret(false);
    const legacyDel = await router.request("/v1/delegation/invoke", {
      method: "POST",
      headers: { "content-type": "application/json", "x-concordia-session-id": "lictor-unstamped-terminal" },
      body: JSON.stringify({ call_name: "echo-sec", args: { msg: "b" }, spawn: true }),
    });
    expect(legacyDel.status).toBeLessThan(300);
    expect(spawned).toHaveLength(2);
  });
});
