/**
 * POST /v1/admin/budgets/people/lookup — 本人から残りを聞かれた持ち主が、 その人の行を ID で探す口。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1・§7.2・§12 (D7)
 */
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
const RAW_ID = "U0ABCDEF123";

async function setup(withKey = true) {
  const db = makeTestDb();
  const keyring = new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(32, 5) }]);
  const store = new PortOrgBudgetStore({ db: testDbPort(db), keyring });
  await store.syncKeyVersions(NOW);
  const admin = new PortOrgBudgetAdmin({ db: testDbPort(db), keyring: () => (withKey ? keyring : null), subsidiaries: async () => [{ id: "sub1", name: "子会社A" }] });
  const app = new Hono().route("/v1/admin/budgets", orgBudgetsRouter({ admin, authorize: adminActorGuard(TOKEN), nowMs: () => NOW }));
  const lookup = (body: unknown, headers: Record<string, string> = ADMIN) =>
    Promise.resolve(app.request("/v1/admin/budgets/people/lookup", { method: "POST", headers, body: JSON.stringify(body) }));
  return { db, store, lookup };
}

describe("POST /v1/admin/budgets/people/lookup (§7.2・D7)", () => {
  it("管理トークンを求める (無ければ 401、 違えば 403)", async () => {
    const { lookup } = await setup();
    expect((await lookup({ platform: "slack", requester_id: RAW_ID }, { "content-type": "application/json" })).status).toBe(401);
    expect((await lookup({ platform: "slack", requester_id: RAW_ID }, { ...ADMIN, "x-concordia-admin-token": "wrong" })).status).toBe(403);
  });

  it("ID にひも付いた行を、 一覧と同じ形で返し、 応答に生の ID を出さず、 キャッシュさせない", async () => {
    const { store, lookup } = await setup();
    const resolved = await store.resolveRequester({ nowMs: NOW, platform: "slack", requesterId: RAW_ID, companyId: "sub1" });
    if (!resolved.ok) throw new Error(resolved.reason);
    const res = await lookup({ platform: "slack", requester_id: RAW_ID });
    expect(res.status).toBe(200);
    expect(res.headers.get("cache-control")).toBe("no-store");
    const text = await res.text();
    expect(text).not.toContain(RAW_ID);
    const body = JSON.parse(text) as { ok: boolean; people: Array<Record<string, unknown>>; missing_versions: number[] };
    expect(body.ok).toBe(true);
    expect(body.missing_versions).toEqual([]);
    expect(body.people).toHaveLength(1);
    expect(body.people[0]).toMatchObject({ id: resolved.person.personId, company_id: "sub1", verified: false, link_count: 1 });
    expect(body.people[0]).toHaveProperty("limits.month");
    expect(body.people[0]).toHaveProperty("usage.day.settled.usd", 0);
  });

  it("見つからなければ空の一覧を返す", async () => {
    const { lookup } = await setup();
    const res = await lookup({ platform: "discord", requester_id: "123456789012345678" });
    expect(res.status).toBe(200);
    expect(await res.json()).toEqual({ ok: true, people: [], missing_versions: [] });
  });

  it("本文の形・ID の形が違えば 400、 鍵が無ければ 503", async () => {
    const { lookup } = await setup();
    expect((await lookup({ platform: "irc", requester_id: RAW_ID })).status).toBe(400);
    expect((await lookup({ platform: "slack", requester_id: RAW_ID, extra: 1 })).status).toBe(400);
    const bad = await lookup({ platform: "discord", requester_id: "not-an-id" });
    expect(bad.status).toBe(400);
    expect(await bad.json()).toEqual({ error: "invalid_requester_id" });
    expect((await (await setup(false)).lookup({ platform: "slack", requester_id: RAW_ID })).status).toBe(503);
  });

  it("探しても DB に生の ID を残さない (CC-OKB-INV-07)", async () => {
    const { db, lookup } = await setup();
    await lookup({ platform: "slack", requester_id: RAW_ID });
    const tables = db.prepare(`SELECT name FROM sqlite_master WHERE type = 'table'`).all() as Array<{ name: string }>;
    for (const { name } of tables) {
      expect(JSON.stringify(db.prepare(`SELECT * FROM "${name}"`).all())).not.toContain(RAW_ID);
    }
  });
});
