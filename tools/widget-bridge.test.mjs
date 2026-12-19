// node --test tools/widget-bridge.test.mjs
import { randomBytes, randomUUID } from "node:crypto";
import { test } from "node:test";
import assert from "node:assert/strict";
import {
  adoptProcessCredentials,
  bridge,
  createOwnerEntryClient,
  extractBearerDeviceKey,
  MAX_POST_BODY_BYTES,
  OWNER_DEVICE_KEY_HEADER,
  resolveOwnerLogin,
  takeWidgetCallerTokenFromEnv,
  WIDGET_CALLER_TOKEN_HEADER,
} from "./widget-bridge.mjs";
import { createReaders, dashboard, usageSnapshot } from "./widget-bridge-data.mjs";

const OWNER = "owner@example.com";
const LIMITS = { providers: [{ key: "claude", remainWeeklyPct: 40, sampledAt: 1797000000, resetWeeklyAt: 1797500000 }, { key: "grok", remainWeeklyPct: 120 }] };
const readers = {
  limits: async () => LIMITS,
  tasks: async (status) => ({ tasks: [{ title: `t-${status}`, status, publicHidden: false }, { title: "hidden", status, publicHidden: true }] }),
  digest: async () => ({ digest: { date: "2026-12-12", content: "# 見出し\n- [記事](https://example.com) 本文" } }),
};

async function call(server, path, login) {
  await new Promise((ok) => server.listen(0, "127.0.0.1", ok));
  try {
    const res = await fetch(`http://127.0.0.1:${server.address().port}${path}`, { headers: login ? { "tailscale-user-login": login } : {} });
    return { status: res.status, body: await res.json() };
  } finally { server.close(); }
}

test("answers only the PC owner's Tailscale login, on the two known paths", async () => {
  assert.equal((await call(bridge(OWNER, readers), "/cc-ai-usage")).status, 403);
  assert.equal((await call(bridge(OWNER, readers), "/cc-ai-usage", "other@example.com")).status, 403);
  assert.equal((await call(bridge(OWNER, readers), "/other", OWNER)).status, 404);
  const usage = await call(bridge(OWNER, readers), "/cc-ai-usage", "Owner@Example.com");
  assert.equal(usage.status, 200);
  assert.deepEqual(usage.body.providers.map((p) => [p.key, p.remainWeeklyPct]), [["chatgpt", null], ["claude", 40], ["gemini", null], ["grok", null]]);
});

test("dashboard keeps sections independent and drops hidden tasks and links", async () => {
  const body = await dashboard({ ...readers, digest: async () => { throw new Error("down"); } });
  assert.equal(body.ai.status, "ok");
  assert.deepEqual(body.actio.items, [{ title: "t-in_progress", status: "in_progress" }, { title: "t-open", status: "open" }]);
  assert.deepEqual(body.memoria, { status: "unavailable", items: [] });
  const ok = await dashboard(readers);
  assert.equal(ok.memoria.items[0].text, "見出し 記事 本文");
});

test("usageSnapshot refuses a payload without known providers", () => {
  assert.throws(() => usageSnapshot({ providers: [] }));
});

test("owner login comes from env or this PC's Tailscale owner, else startup fails", async () => {
  assert.equal(await resolveOwnerLogin({ CC_WIDGET_LOGIN: " Owner@Example.com " }), OWNER);
  const status = JSON.stringify({ Self: { UserID: 7 }, User: { 7: { LoginName: OWNER } } });
  assert.equal(await resolveOwnerLogin({}, async () => status), OWNER);
  await assert.rejects(resolveOwnerLogin({}, async () => JSON.stringify({ Self: {} })));
});

test("readers need loopback URLs and send the owner view key to Concordia only", async () => {
  assert.throws(() => createReaders({ CONCORDIA_URL: "http://example.com", ACTIO_URL: "http://127.0.0.1:1", MEMORIA_SERVER_URL: "http://127.0.0.1:2" }));
  const seen = [];
  const fake = async (url, init) => { seen.push({ url, headers: init.headers }); return new Response("{}", { status: 200 }); };
  const r = createReaders({ CONCORDIA_URL: "http://127.0.0.1:1", ACTIO_URL: "http://127.0.0.1:2", MEMORIA_SERVER_URL: "http://127.0.0.1:3" }, fake);
  await r.limits(); await r.tasks("open");
  assert.deepEqual(seen[0].headers, {}); // 鍵ファイルが無ければ付けない
  assert.equal(seen[1].url, "http://127.0.0.1:2/api/tasks?scope=owned&limit=8&status=open");
});

test("drops DB and KVS credentials from env at the entry, whatever the key case", () => {
  const env = { concordia_database_url: "x", CONCORDIA_KVS_HMAC_KEY: "y", CONCORDIA_URL: "http://127.0.0.1:1" };
  assert.deepEqual(adoptProcessCredentials(env), ["CONCORDIA_DATABASE_URL", "CONCORDIA_KVS_HMAC_KEY"]);
  assert.deepEqual(Object.keys(env), ["CONCORDIA_URL"]);
});

async function callRaw(server, method, path, headers = {}, body = undefined) {
  await new Promise((ok) => server.listen(0, "127.0.0.1", ok));
  try {
    const res = await fetch(`http://127.0.0.1:${server.address().port}${path}`, {
      method,
      headers,
      ...(body !== undefined ? { body } : {}),
    });
    return {
      status: res.status,
      cacheControl: res.headers.get("cache-control"),
      body: await res.json(),
    };
  } finally { server.close(); }
}

test("takes CONCORDIA_WIDGET_CALLER_TOKEN from env, deletes all case variants, and rejects < 32 chars", () => {
  const valid = randomBytes(24).toString("hex");
  const env = { concordia_widget_caller_token: ` ${valid} `, CONCORDIA_WIDGET_CALLER_TOKEN: valid, KEEP: "1" };
  assert.equal(takeWidgetCallerTokenFromEnv(env), valid);
  assert.deepEqual(Object.keys(env), ["KEEP"]);

  const shortEnv = { CONCORDIA_WIDGET_CALLER_TOKEN: randomBytes(8).toString("hex") };
  assert.equal(takeWidgetCallerTokenFromEnv(shortEnv), null);
  assert.deepEqual(Object.keys(shortEnv), []);
});

test("owner entry routes enforce owner login, 16 KiB limit, JSON validation, and Bearer -> x-concordia-owner-device forwarding", async () => {
  const callerToken = randomBytes(24).toString("hex");
  const deviceKey = randomBytes(24).toString("base64url");
  const seen = [];
  const fakeFetch = async (url, init) => {
    seen.push({ url, method: init.method, headers: init.headers, body: init.body });
    if (url.endsWith("/v1/owner-entry/options")) {
      return Response.json({ projects: [{ code: "Cc", project: "Concordia" }], sessions: [], commanders: ["claude", "neon"] });
    }
    if (init.headers[OWNER_DEVICE_KEY_HEADER] !== deviceKey) {
      return Response.json({ error: "owner_device_key_rejected", reason: "invalid" }, { status: 403 });
    }
    return Response.json({ ok: true, forwarded: url }, { status: url.endsWith("/tasks") ? 201 : 200 });
  };
  const ownerEntry = createOwnerEntryClient({ CONCORDIA_URL: "http://127.0.0.1:11111" }, callerToken, fakeFetch);

  // 非持ち主の GET /cc-entry と POST /cc-task は 403
  assert.equal((await callRaw(bridge(OWNER, readers, ownerEntry), "GET", "/cc-entry", { "tailscale-user-login": "other@example.com" })).status, 403);
  assert.equal((await callRaw(
    bridge(OWNER, readers, ownerEntry),
    "POST",
    "/cc-task",
    { "tailscale-user-login": "other@example.com", authorization: `Bearer ${deviceKey}` },
    JSON.stringify({ request_id: randomUUID() }),
  )).status, 403);

  // GET /cc-entry は持ち主ログインで 200 & Cache-Control: no-store
  const entry = await callRaw(bridge(OWNER, readers, ownerEntry), "GET", "/cc-entry", { "tailscale-user-login": OWNER });
  assert.equal(entry.status, 200);
  assert.equal(entry.cacheControl, "no-store");
  assert.equal(seen.at(-1).headers[WIDGET_CALLER_TOKEN_HEADER], callerToken);

  // POST 本文 > 16 KiB は 413
  const oversized = JSON.stringify({ data: "a".repeat(MAX_POST_BODY_BYTES + 128) });
  assert.equal((await callRaw(
    bridge(OWNER, readers, ownerEntry),
    "POST",
    "/cc-task",
    { "tailscale-user-login": OWNER, authorization: `Bearer ${deviceKey}` },
    oversized,
  )).status, 413);

  // 不正 JSON・配列 JSON は 400
  assert.equal((await callRaw(
    bridge(OWNER, readers, ownerEntry),
    "POST",
    "/cc-task",
    { "tailscale-user-login": OWNER, authorization: `Bearer ${deviceKey}` },
    "{not-json",
  )).status, 400);
  assert.equal((await callRaw(
    bridge(OWNER, readers, ownerEntry),
    "POST",
    "/cc-task",
    { "tailscale-user-login": OWNER, authorization: `Bearer ${deviceKey}` },
    "[]",
  )).status, 400);

  // Bearer 無しは 403
  assert.equal((await callRaw(
    bridge(OWNER, readers, ownerEntry),
    "POST",
    "/cc-task",
    { "tailscale-user-login": OWNER },
    JSON.stringify({ request_id: randomUUID() }),
  )).status, 403);

  // Bearer 不一致は Concordia の 403 をそのまま返す
  assert.equal((await callRaw(
    bridge(OWNER, readers, ownerEntry),
    "POST",
    "/cc-task",
    { "tailscale-user-login": OWNER, authorization: `Bearer ${randomBytes(24).toString("base64url")}` },
    JSON.stringify({ request_id: randomUUID() }),
  )).status, 403);

  // 正常 POST (/cc-task, /cc-instruction, /cc-session-input) はヘッダー載せ替え + 呼び出し元トークン付きで転送
  for (const [path, expectedSuffix, expectedStatus] of [
    ["/cc-task", "/v1/owner-entry/tasks", 201],
    ["/cc-instruction", "/v1/owner-entry/instructions", 200],
    ["/cc-session-input", "/v1/owner-entry/session-inputs", 200],
  ]) {
    const res = await callRaw(
      bridge(OWNER, readers, ownerEntry),
      "POST",
      path,
      { "tailscale-user-login": OWNER, authorization: `Bearer ${deviceKey}` },
      JSON.stringify({ request_id: randomUUID() }),
    );
    assert.equal(res.status, expectedStatus);
    assert.equal(res.cacheControl, "no-store");
    const last = seen.at(-1);
    assert.ok(last.url.endsWith(expectedSuffix));
    assert.equal(last.headers[WIDGET_CALLER_TOKEN_HEADER], callerToken);
    assert.equal(last.headers[OWNER_DEVICE_KEY_HEADER], deviceKey);
    assert.equal(last.headers.authorization, undefined);
  }

  assert.equal(extractBearerDeviceKey(`Bearer ${deviceKey}`), deviceKey);
  assert.equal(extractBearerDeviceKey("Basic abc"), null);
});
