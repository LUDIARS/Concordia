import { randomBytes, randomUUID } from "node:crypto";
import { afterEach, describe, expect, it } from "vitest";
import { _resetPendingDelegationSpawns } from "../control/pending-delegation-spawns.js";
import type { SpawnRequest, SpawnResult } from "../control/spawner.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import { LAUNCH_PROPOSAL_ID_METADATA_KEY } from "../launch-proposals/proposal-domain.js";
import { OWNER_DEVICE_KEY_HEADER } from "../owner-widget-entry/device-key-domain.js";
import {
  OWNER_ENTRY_METADATA_KEY,
  selectOwnerEntrySessionOptions,
  validateOwnerEntrySessionTarget,
} from "../owner-widget-entry/owner-entry-policy.js";
import { OWNER_TICKET_ID_METADATA_KEY } from "../personal-contract/owner-ticket.js";
import { WIDGET_CALLER_TOKEN_HEADER } from "../shared/widget-caller-token.js";
import type { TaskStore } from "../taskflow/store.js";
import {
  makeTestApp,
  TEST_WIDGET_CALLER_HEADERS,
} from "../../tests/helpers/test-app.js";

function makeFakeTaskStore(createdCalls: Array<Record<string, unknown>>): TaskStore {
  return {
    scan: async () => [],
    findForProject: async () => [],
    findByRelativePath: async () => null,
    relativePath: (doc) => doc.path,
    writeRemainingTasks: async () => ({ created: [], existed: [] }),
    create: async (input) => {
      createdCalls.push({ ...input });
      const ref = `actio:${randomUUID()}`;
      return {
        path: ref,
        repoPath: input.repoPath,
        title: input.title,
        body: input.body,
        frontmatter: {
          title: input.title,
          kind: input.kind,
          memory_links: input.memoryLinks ?? [],
        },
        runtime: { status: "open" },
      } as never;
    },
  };
}

describe("/v1/owner-entry HTTP API (段 3 受け入れ条件 1〜5・7)", () => {
  afterEach(() => {
    _resetPendingDelegationSpawns();
  });

  it("受け入れ条件 2: ウィジェット呼び出し元トークンが無い・違う・未設定・プロキシ経由の直接呼び出しをすべて断る", async () => {
    const env = await makeTestApp();
    const { plaintext } = await env.ownerDeviceKeys.issue("iPhone");
    const deviceHeaders = { [OWNER_DEVICE_KEY_HEADER]: plaintext };

    // ヘッダー無し → 401
    expect((await env.app.request("/v1/owner-entry/options")).status).toBe(401);
    expect(
      (await env.app.request("/v1/owner-entry/tasks", {
        method: "POST",
        headers: { "content-type": "application/json", ...deviceHeaders },
        body: JSON.stringify({ request_id: randomUUID(), project: "Cc", title: "t", body: "b" }),
      })).status,
    ).toBe(401);

    // 不一致 → 403
    const wrongCaller = { [WIDGET_CALLER_TOKEN_HEADER]: randomBytes(24).toString("hex") };
    expect((await env.app.request("/v1/owner-entry/options", { headers: wrongCaller })).status).toBe(403);

    // プロキシヘッダー付き (非直接 loopback) → 403
    const proxied = await env.app.request("/v1/owner-entry/options", {
      headers: { ...TEST_WIDGET_CALLER_HEADERS, "x-forwarded-for": "203.0.113.10" },
    });
    expect(proxied.status).toBe(403);

    // 未設定 (null) → 403 fail-closed
    const unconfigured = await makeTestApp({ widgetCallerToken: null });
    expect((await unconfigured.app.request("/v1/owner-entry/options", { headers: TEST_WIDGET_CALLER_HEADERS })).status).toBe(403);
  }, 30_000);

  it("受け入れ条件 1 (Concordia 側): 端末の鍵が 0 本・欠落・不一致・失効済みなら POST を全て 403 で断り、GET は動く", async () => {
    const env = await makeTestApp();
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });

    // 鍵が 0 本でも GET /options は動く
    const opt0 = await env.app.request("/v1/owner-entry/options", { headers: TEST_WIDGET_CALLER_HEADERS });
    expect(opt0.status).toBe(200);
    expect(opt0.headers.get("cache-control")).toBe("no-store");

    // 鍵が 0 本のあいだ POST は全て 403 (no_active_keys)
    const noKeys = await env.app.request("/v1/owner-entry/tasks", {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_WIDGET_CALLER_HEADERS },
      body: JSON.stringify({ request_id: randomUUID(), project: "Cc", title: "t", body: "b" }),
    });
    expect(noKeys.status).toBe(403);
    expect((await noKeys.json()) as Record<string, unknown>).toMatchObject({ reason: "no_active_keys" });

    // 鍵を 2 本発行し、1 本を失効する
    const k1 = await env.ownerDeviceKeys.issue("Active iPhone");
    const k2 = await env.ownerDeviceKeys.issue("Revoked iPhone");
    await env.ownerDeviceKeys.revoke(k2.key.id);

    // 欠落 → 403 missing
    const missing = await env.app.request("/v1/owner-entry/tasks", {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_WIDGET_CALLER_HEADERS },
      body: JSON.stringify({ request_id: randomUUID(), project: "Cc", title: "t", body: "b" }),
    });
    expect(missing.status).toBe(403);
    expect((await missing.json()) as Record<string, unknown>).toMatchObject({ reason: "missing" });

    // 不一致 → 403 invalid
    const invalid = await env.app.request("/v1/owner-entry/tasks", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        ...TEST_WIDGET_CALLER_HEADERS,
        [OWNER_DEVICE_KEY_HEADER]: randomBytes(24).toString("base64url"),
      },
      body: JSON.stringify({ request_id: randomUUID(), project: "Cc", title: "t", body: "b" }),
    });
    expect(invalid.status).toBe(403);
    expect((await invalid.json()) as Record<string, unknown>).toMatchObject({ reason: "invalid" });

    // 失効済み → 403 revoked
    const revoked = await env.app.request("/v1/owner-entry/tasks", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        ...TEST_WIDGET_CALLER_HEADERS,
        [OWNER_DEVICE_KEY_HEADER]: k2.plaintext,
      },
      body: JSON.stringify({ request_id: randomUUID(), project: "Cc", title: "t", body: "b" }),
    });
    expect(revoked.status).toBe(403);
    expect((await revoked.json()) as Record<string, unknown>).toMatchObject({ reason: "revoked" });

    // 最後の有効鍵も失効すると再び no_active_keys
    await env.ownerDeviceKeys.revoke(k1.key.id);
    const allRevoked = await env.app.request("/v1/owner-entry/tasks", {
      method: "POST",
      headers: {
        "content-type": "application/json",
        ...TEST_WIDGET_CALLER_HEADERS,
        [OWNER_DEVICE_KEY_HEADER]: k1.plaintext,
      },
      body: JSON.stringify({ request_id: randomUUID(), project: "Cc", title: "t", body: "b" }),
    });
    expect(allRevoked.status).toBe(403);
    expect((await allRevoked.json()) as Record<string, unknown>).toMatchObject({ reason: "no_active_keys" });
  }, 30_000);

  it("受け入れ条件 3 & 5: tasks → instructions が request_id べき等で 1 回だけ動き、券 (widget-instruction) 経由で launch_origin=self・owner_entry=widget になる", async () => {
    const createdTasks: Array<Record<string, unknown>> = [];
    const spawns: SpawnRequest[] = [];
    const env = await makeTestApp({
      taskStore: makeFakeTaskStore(createdTasks),
      sessionSpawn: (req): SpawnResult => {
        spawns.push(req);
        return { ok: true, pid: 555, command: ["lictor", req.provider] };
      },
    });
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });
    const { plaintext } = await env.ownerDeviceKeys.issue("iPhone 16");
    const postHeaders = {
      "content-type": "application/json",
      ...TEST_WIDGET_CALLER_HEADERS,
      [OWNER_DEVICE_KEY_HEADER]: plaintext,
    };

    // 1) POST /v1/owner-entry/tasks (同じ request_id を 2 回送ってもタスクも提案も 1 回だけ)
    const taskReqId = randomUUID();
    const taskBody = JSON.stringify({
      request_id: taskReqId,
      project: "Cc",
      title: "段 3 ウィジェット登録タスク",
      body: "タスク詳細を記載する。",
      kind: "実装",
    });
    const [tRes1, tRes2] = await Promise.all([
      env.app.request("/v1/owner-entry/tasks", { method: "POST", headers: postHeaders, body: taskBody }),
      env.app.request("/v1/owner-entry/tasks", { method: "POST", headers: postHeaders, body: taskBody }),
    ]);
    expect(tRes1.status).toBe(201);
    expect(tRes2.status).toBe(201);
    expect(createdTasks).toHaveLength(1);
    expect(createdTasks[0]!.sourceRef).toBe(`owner-entry:widget:${taskReqId}`);
    const tJson1 = (await tRes1.json()) as { reference: string; proposal_id: string };
    const tJson2 = (await tRes2.json()) as { reference: string; proposal_id: string };
    expect(tJson2).toEqual(tJson1);
    expect(tJson1.proposal_id).toBeTruthy();

    // 2) POST /v1/owner-entry/instructions (同じ request_id を 2 回送っても起動は 1 回だけ)
    const instReqId = randomUUID();
    const instBody = JSON.stringify({
      request_id: instReqId,
      project: "Cc",
      text: "実装とテストまで進めてください。",
      task_reference: tJson1.reference,
      stages: ["implement", "refute"],
      commander: "neon",
    });
    const iRes1 = await env.app.request("/v1/owner-entry/instructions", { method: "POST", headers: postHeaders, body: instBody });
    const iRes2 = await env.app.request("/v1/owner-entry/instructions", { method: "POST", headers: postHeaders, body: instBody });
    expect(iRes1.status).toBe(200);
    expect(iRes2.status).toBe(200);
    expect(spawns).toHaveLength(1);
    expect(spawns[0]!.origin).toBe("self");
    expect(spawns[0]!.provider).toBe("agy");

    const iJson1 = (await iRes1.json()) as {
      proposal_id: string;
      ticket_id: string;
      launch_origin: string;
      owner_entry: string;
      spawn_id: string;
    };
    const iJson2 = (await iRes2.json()) as typeof iJson1;
    expect(iJson2).toEqual(iJson1);
    expect(iJson1.proposal_id).toBe(tJson1.proposal_id);
    expect(iJson1.launch_origin).toBe("self");
    expect(iJson1.owner_entry).toBe("widget");

    // 券は widget-instruction / widget-caller+owner-device
    const ticket = await env.ownerTickets.findById(iJson1.ticket_id);
    expect(ticket?.issued_via).toBe("widget-instruction");
    expect(ticket?.evidence).toBe("widget-caller+owner-device");

    // Lictor からのセッション登録で launch_origin=self, owner_entry="widget", owner_ticket_id, launch_proposal_id が焼かれる
    const regRes = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-widget-1",
        provider: "antigravity-cli",
        repo_path: env.logsDir,
        host: "h",
        metadata: { concordia_spawn_id: iJson1.spawn_id },
      }),
    });
    expect(regRes.status).toBe(200);
    const meta = ((await regRes.json()) as { session: { metadata: Record<string, unknown> } }).session.metadata;
    expect(meta.launch_origin).toBe("self");
    expect(meta[OWNER_ENTRY_METADATA_KEY]).toBe("widget");
    expect(meta[OWNER_TICKET_ID_METADATA_KEY]).toBe(iJson1.ticket_id);
    expect(meta[LAUNCH_PROPOSAL_ID_METADATA_KEY]).toBe(iJson1.proposal_id);

    // HTTP から owner_entry を直接書き込もうとすると 400 で拒否される
    const forged = await env.app.request("/v1/sessions", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({
        id: "sess-forged-entry",
        provider: "claude-code",
        repo_path: env.logsDir,
        host: "h",
        metadata: { [OWNER_ENTRY_METADATA_KEY]: "widget" },
      }),
    });
    expect(forged.status).toBe(400);
  }, 30_000);

  it("受け入れ条件 3, 4 & 7: options と session-inputs は本人 active セッションのみ許可し、トークン無し owner-widget inject を断る", async () => {
    const env = await makeTestApp();
    await env.projectCodes.register({
      code: "Cc",
      project: "Concordia",
      repoPath: env.logsDir,
      repoOrigin: "LUDIARS/Concordia",
      addedBy: "owner",
    });
    const now = Math.floor(Date.now() / 1000);
    const insert = (id: string, status: "active" | "ended", metadata: Record<string, unknown> | null) =>
      env.repo.insertSession({
        id,
        provider: "claude-code",
        repo_path: env.logsDir,
        repo_origin: "LUDIARS/Concordia",
        branch: "main",
        host: "h",
        started_at: now,
        last_seen_at: now,
        transcript_path: null,
        metadata: metadata ? JSON.stringify(metadata) : null,
      }).then(() => status === "ended" ? env.repo.setStatus(id, "ended", now, now) : undefined);

    await insert("sess-owner", "active", { launch_origin: "self" });
    await insert("sess-sub", "active", { launch_origin: "self", subsidiary_id: "sub_glab" });
    await insert("sess-consult", "active", { consult_api: { requesterId: "u1" } });
    await insert("sess-separate", "active", { account: "separate" });
    await insert("sess-ended", "ended", { launch_origin: "self" });

    // options には本人 active の sess-owner のみが出る
    const optRes = await env.app.request("/v1/owner-entry/options", { headers: TEST_WIDGET_CALLER_HEADERS });
    expect(optRes.status).toBe(200);
    const optBody = (await optRes.json()) as {
      projects: Array<{ code: string; project: string }>;
      sessions: Array<{ session_id: string }>;
      commanders: string[];
    };
    expect(optBody.projects).toEqual([{ code: "Cc", project: "Concordia" }]);
    expect(optBody.sessions.map((s) => s.session_id)).toEqual(["sess-owner"]);
    expect(optBody.commanders).toEqual(["claude", "neon"]);

    const { plaintext } = await env.ownerDeviceKeys.issue("iPhone");
    const postHeaders = {
      "content-type": "application/json",
      ...TEST_WIDGET_CALLER_HEADERS,
      [OWNER_DEVICE_KEY_HEADER]: plaintext,
    };

    // 子会社・相談 API・別アカウントは 403、終了済みは 409
    for (const deniedId of ["sess-sub", "sess-consult", "sess-separate"]) {
      const denied = await env.app.request("/v1/owner-entry/session-inputs", {
        method: "POST",
        headers: postHeaders,
        body: JSON.stringify({ request_id: randomUUID(), session_id: deniedId, text: "hello" }),
      });
      expect(denied.status).toBe(403);
    }
    const endedRes = await env.app.request("/v1/owner-entry/session-inputs", {
      method: "POST",
      headers: postHeaders,
      body: JSON.stringify({ request_id: randomUUID(), session_id: "sess-ended", text: "hello" }),
    });
    expect(endedRes.status).toBe(409);

    // 本人 active セッションへの入力は owner-widget で配信され、同じ request_id の再送は 1 回だけ
    const delivered: ConcordiaEvent[] = [];
    const unsub = eventBus.subscribe((ev) => {
      if (ev.type === "session.inject" && ev.target_session_id === "sess-owner") delivered.push(ev);
    });
    try {
      const inputReqId = randomUUID();
      const inputBody = JSON.stringify({ request_id: inputReqId, session_id: "sess-owner", text: "進捗を教えて" });
      const s1 = await env.app.request("/v1/owner-entry/session-inputs", { method: "POST", headers: postHeaders, body: inputBody });
      const s2 = await env.app.request("/v1/owner-entry/session-inputs", { method: "POST", headers: postHeaders, body: inputBody });
      expect(s1.status).toBe(200);
      expect(s2.status).toBe(200);
      expect(await s2.json()).toEqual(await s1.json());
      expect(delivered).toHaveLength(1);
      expect(delivered[0]).toMatchObject({ type: "session.inject", source: "owner-widget", text: "進捗を教えて" });
    } finally {
      unsub();
    }

    // 受け入れ条件 7: /v1/sessions/:id/inject でトークン無しの owner-widget 自己申告は 403 で断る
    const forgedInject = await env.app.request("/v1/sessions/sess-owner/inject", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ text: "forged", source: "owner-widget" }),
    });
    expect(forgedInject.status).toBe(403);
    expect(await forgedInject.json()).toEqual({ error: "widget_caller_token_required" });

    // 正しいウィジェット呼び出し元トークン付きなら 200 で通る
    const validInject = await env.app.request("/v1/sessions/sess-owner/inject", {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_WIDGET_CALLER_HEADERS },
      body: JSON.stringify({ text: "legit", source: "owner-widget" }),
    });
    expect(validInject.status).toBe(200);
  }, 30_000);
});

describe("owner-entry の本人セッション判定と秘密の強制 (段 6)", () => {
  const candidate = (id: string, metadata: string | null) => ({
    id, status: "active", metadata, repo_path: "E:/repo", provider: "claude-code", branch: "main",
  }) as Parameters<typeof selectOwnerEntrySessionOptions>[0][number];

  it("強制 OFF では起点の記録が無いセッションも今までどおり本人扱いする", () => {
    const sessions = [candidate("no-meta", null), candidate("self", JSON.stringify({ launch_origin: "self" })), candidate("no-origin", JSON.stringify({ project: "Cc" }))];
    expect(selectOwnerEntrySessionOptions(sessions, () => "Cc").map((s) => s.session_id)).toEqual(["no-meta", "self", "no-origin"]);
    expect(validateOwnerEntrySessionTarget({ status: "active", metadata: null })).toEqual({ ok: true });
  });

  it("強制 ON では起点の記録が無いセッションを options から外し、session-inputs の送信先として 403 で断る", () => {
    const strict = { requireExplicitSelf: true };
    const sessions = [candidate("no-meta", null), candidate("self", JSON.stringify({ launch_origin: "self" })), candidate("no-origin", JSON.stringify({ project: "Cc" }))];
    expect(selectOwnerEntrySessionOptions(sessions, () => "Cc", strict).map((s) => s.session_id)).toEqual(["self"]);
    expect(validateOwnerEntrySessionTarget({ status: "active", metadata: null }, strict)).toEqual({ ok: false, status: 403, error: "session_not_owner_personal" });
    expect(validateOwnerEntrySessionTarget({ status: "active", metadata: JSON.stringify({ project: "Cc" }) }, strict)).toEqual({ ok: false, status: 403, error: "session_not_owner_personal" });
    expect(validateOwnerEntrySessionTarget({ status: "active", metadata: JSON.stringify({ launch_origin: "self" }) }, strict)).toEqual({ ok: true });
  });
});
