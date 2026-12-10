import { Hono } from "hono";
import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { RequesterHmacKeyring } from "../org-budget/requester-hmac.js";
import { PortOrgBudgetAdmin } from "../org-budget/port-org-budget-admin.js";
import { PortOrgBudgetStore } from "../org-budget/port-org-budget-store.js";
import { adminActorGuard } from "./admin-actor-guard.js";
import { orgBudgetsRouter } from "./org-budgets.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");
const TOKEN = "owner-token";
const ADMIN = { "x-concordia-admin-token": TOKEN, "content-type": "application/json" };
const KEY = Buffer.alloc(32, 5);
const RAW_ID = "U0ABCDEF123";

async function setup(configured: string | null = TOKEN) {
  const db = makeTestDb();
  const keyring = new RequesterHmacKeyring([{ version: 1, key: KEY }]);
  const store = new PortOrgBudgetStore({ db: testDbPort(db), keyring });
  await store.syncKeyVersions(NOW);
  const admin = new PortOrgBudgetAdmin({ db: testDbPort(db), keyring: () => keyring, subsidiaries: async () => [{ id: "sub1", name: "子会社A" }] });
  const app = new Hono().route("/v1/admin/budgets", orgBudgetsRouter({ admin, authorize: adminActorGuard(configured), nowMs: () => NOW }));
  const call = (method: string, path: string, body?: unknown, headers: Record<string, string> = ADMIN) =>
    Promise.resolve(app.request(`/v1/admin/budgets${path}`, { method, headers, ...(body === undefined ? {} : { body: JSON.stringify(body) }) }));
  return { db, store, call };
}

describe("/v1/admin/budgets (spec §7.1)", () => {
  it("読み出しを含めて管理トークンを求める (CC-OKB-INV-09): 無ければ 401、 違えば 403、 未設定なら 403", async () => {
    const { call } = await setup();
    for (const path of ["/org", "/companies", "/people", "/ledger", "/refusals", "/stop", "/hmac-keys", "/log", "/self"]) {
      expect((await call("GET", path, undefined, {})).status, path).toBe(401);
      expect((await call("GET", path, undefined, { "x-concordia-admin-token": "wrong" })).status, path).toBe(403);
      expect((await call("GET", path)).status, path).toBe(200);
    }
    expect((await call("PUT", "/stop", { stopped: true }, {})).status).toBe(401);
    const unconfigured = await setup(null);
    expect((await unconfigured.call("GET", "/org")).status).toBe(403);
  });

  it("組織・会社の段を USD で保存して読み出す。 検査に落ちたら 400 と問題を返す", async () => {
    const { call } = await setup();
    const put = await call("PUT", "/org/anthropic", { day: { usd: null, turns: null }, month: { usd: 100, turns: null }, reserve_usd: 20, reason: "初期" });
    expect(put.status).toBe(200);
    const org = await (await call("GET", "/org/anthropic")).json();
    expect(org).toMatchObject({ vendor: "anthropic", config: { month: { usd: 100, turns: null }, reserve_usd: 20 }, reserve_ok: true });
    const over = await call("PUT", "/companies/sub1", { day: { usd: null, turns: null }, month: { usd: 90, turns: null } });
    expect(over.status).toBe(400);
    expect(await over.json()).toMatchObject({ error: "invalid_config", issues: [{ code: "reserve_exceeded" }] });
    const ok = await call("PUT", "/companies/sub1", {
      day: { usd: 5, turns: null }, month: { usd: 50, turns: null },
      newcomer_person: { day: { usd: 0.5, turns: 5 }, month: { usd: 2, turns: 20 } }, max_new_requesters_per_day: 3,
    });
    expect(ok.status).toBe(200);
    const company = await (await call("GET", "/companies/sub1")).json();
    expect(company).toMatchObject({ name: "子会社A", required_missing: false, config: { month: { usd: 50 }, newcomer_person: { month: { usd: 2, turns: 20 } }, max_new_requesters_per_day: 3 } });
    expect((await call("PUT", "/org/nope", { day: { usd: 1, turns: null }, month: { usd: 1, turns: null }, reserve_usd: 0 })).status).toBe(404);
    expect((await call("PUT", "/org/anthropic", { day: { usd: -1, turns: null }, month: { usd: 1, turns: null }, reserve_usd: 0 })).status).toBe(400);
  });

  it("人の一覧・確認済みへの引き上げ・ひも付け・まとめ。 応答と管理の記録に生の ID と鍵を出さない", async () => {
    const { call, store } = await setup();
    const resolved = await store.resolveRequester({ nowMs: NOW, platform: "discord", requesterId: "123456789012345678", companyId: "sub1" });
    if (!resolved.ok) throw new Error(resolved.reason);
    const personId = resolved.person.personId;
    expect((await call("PUT", `/people/${personId}/limits`, { verified: true, reason: "確かめた" })).status).toBe(200);
    const link = await call("POST", `/people/${personId}/links`, { platform: "slack", requester_id: RAW_ID, reason: "同じ人" });
    expect(link.status).toBe(200);
    expect((await call("POST", `/people/${personId}/links`, { platform: "slack", requester_id: RAW_ID })).status).toBe(409);
    const people = await (await call("GET", "/people?company_id=sub1")).json();
    expect(people).toMatchObject({ total: 1, people: [{ id: personId, verified: true, link_count: 2, limits: { month: { usd: 30 } } }] });
    const responses = await Promise.all(["/people", `/people/${personId}/links`, "/log", "/hmac-keys"].map(async (path) => JSON.stringify(await (await call("GET", path)).json())));
    for (const text of responses) {
      expect(text).not.toContain(RAW_ID);
      expect(text).not.toContain("123456789012345678");
      expect(text).not.toContain(KEY.toString("base64"));
      expect(text).not.toContain(KEY.toString("hex"));
    }
    expect((await call("POST", "/people/merge", { from: personId, into: "missing" })).status).toBe(404);
    expect((await call("PUT", "/people/missing/limits", { verified: true })).status).toBe(404);
  });

  it("停止スイッチを入れて読む", async () => {
    const { call, store } = await setup();
    expect((await call("PUT", "/stop", { stopped: true, reason: "点検" })).status).toBe(200);
    expect(await (await call("GET", "/stop")).json()).toEqual({ stopped: true, reason: "点検", updated_at: NOW });
    expect(await store.isStopped()).toBe(true);
    const log = await (await call("GET", "/log")).json();
    expect(log.entries[0]).toMatchObject({ action: "stop.put", reason: "点検" });
  });

  it("鍵の版に漏えいの印を付ける", async () => {
    const { call } = await setup();
    expect((await call("POST", "/hmac-keys", { version: 1, state: "leaked", reason: "漏えい" })).status).toBe(200);
    expect(await (await call("GET", "/hmac-keys")).json()).toEqual({ keys: [{ version: 1, state: "leaked", loaded: true, link_count: 0 }], write_version: null, missing_versions: [] });
    expect((await call("POST", "/hmac-keys", { version: 1, state: "active" })).status).toBe(409);
  });
});
