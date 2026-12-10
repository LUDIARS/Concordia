/**
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1 の 5・§7.1・§12 (D8)
 * 予算の画面の会社の行が、 組織キーで動いているセッションの数を会社の段の同時セッション上限と並べて返すことを、
 * 実の DB (一時の SQLite) で確かめる。 個人契約のセッションは数えない。
 */
import { Hono } from "hono";
import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { OrgBudgetSessionsRepo } from "../db/org-budget-sessions-repo.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { PortOrgBudgetAdmin } from "../org-budget/port-org-budget-admin.js";
import { adminActorGuard } from "./admin-actor-guard.js";
import { orgBudgetsRouter } from "./org-budgets.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");
const ADMIN = { "x-concordia-admin-token": "owner-token", "content-type": "application/json" };

async function addSession(repo: SessionsRepo, id: string, provider: string, subsidiaryId: string | null): Promise<void> {
  await repo.insertSession({
    id, provider: provider as never, repo_path: "/w", repo_origin: null, branch: null, host: "h",
    started_at: 1, last_seen_at: 1, transcript_path: null, metadata: subsidiaryId ? JSON.stringify({ subsidiary_id: subsidiaryId, consult_api: { org_budget: { company_id: subsidiaryId } } }) : null,
  });
}

describe("GET /v1/admin/budgets/companies — 同時セッション", () => {
  it("組織キーのセッションだけを数え、 会社の段の上限と達したかを返す", async () => {
    const db = makeTestDb();
    const sessions = new SessionsRepo(testDbPort(db));
    await addSession(sessions, "a", "consult-api", "sub1");
    await addSession(sessions, "b", "consult-api", "sub1");
    await addSession(sessions, "cli", "claude", "sub1");
    await addSession(sessions, "cli-hq", "claude", null);
    const admin = new PortOrgBudgetAdmin({ db: testDbPort(db), keyring: () => null, subsidiaries: async () => [{ id: "sub1", name: "子会社A" }] });
    const active = new OrgBudgetSessionsRepo(testDbPort(db));
    const app = new Hono().route("/v1/admin/budgets", orgBudgetsRouter({
      admin, authorize: adminActorGuard("owner-token"), nowMs: () => NOW, activeSessionsByCompany: () => active.activeByCompany(),
    }));
    const call = (method: string, path: string, body?: unknown) =>
      Promise.resolve(app.request(`/v1/admin/budgets${path}`, { method, headers: ADMIN, ...(body === undefined ? {} : { body: JSON.stringify(body) }) }));

    expect((await call("PUT", "/org/anthropic", { day: { usd: null, turns: null }, month: { usd: 100, turns: null }, reserve_usd: 0 })).status).toBe(200);
    expect((await call("PUT", "/companies/sub1", {
      day: { usd: null, turns: null }, month: { usd: 50, turns: null }, max_sessions: 2, max_sessions_per_person: 1,
    })).status).toBe(200);

    const { companies } = await (await call("GET", "/companies")).json() as { companies: Array<{ company_id: string; sessions: unknown }> };
    expect(companies.find((company) => company.company_id === "sub1")?.sessions).toEqual({ active: 2, max: 2, max_per_person: 1, reached: true });
    expect(companies.find((company) => company.company_id === "hq")?.sessions).toMatchObject({ active: 0, max: null, reached: false });
    // 読み出しにも管理トークンを求める (CC-OKB-INV-09)。
    expect((await app.request("/v1/admin/budgets/companies")).status).toBe(401);
  });
});
