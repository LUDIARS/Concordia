// node --test tools/widget-bridge.test.mjs
import { test } from "node:test";
import assert from "node:assert/strict";
import { adoptProcessCredentials, bridge, resolveOwnerLogin } from "./widget-bridge.mjs";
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
