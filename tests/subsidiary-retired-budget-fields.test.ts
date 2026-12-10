import { Hono } from "hono";
import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { subsidiaryRouter } from "../src/api/subsidiary.js";
import { DelegationRepo } from "../src/db/delegation-repo.js";
import { SubsidiaryRepo } from "../src/db/subsidiary-repo.js";
import { TeamsRepo } from "../src/db/teams-repo.js";

// 子会社の設定 API は、 外した旧の予算と上限の項目を受け取らず、 応答にも出さない。
// - 日次の予算・個人の月間分の既定値: 旧の予算の仕組みの撤去 (spec/feature/org-key-budget.md D5・B10)。
// - 同時セッション上限 (max_sessions): 組織キー予算の会社の段へ移した (org-key-budget.md §6.1 の 5・D8)。 列は移行 180 で外した。

function makeApp() {
  const db = makeTestDb();
  const repo = new SubsidiaryRepo(testDbPort(db));
  const app = new Hono().route("/v1/subsidiaries", subsidiaryRouter({
    repo,
    delegationRepo: new DelegationRepo(testDbPort(db)),
    manager: { isRunning: () => false, stop: async () => ({ ok: true }) } as never,
    secretBox: { encrypt: (s: string) => s, decrypt: (s: string) => s } as never,
    teams: new TeamsRepo(testDbPort(db)),
  }));
  return { app, db };
}

async function send(app: Hono, method: string, path: string, body: unknown) {
  const res = await app.request(path, { method, headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
  return { status: res.status, body: await res.json().catch(() => null) as { subsidiary?: Record<string, unknown> } | null };
}

const RETIRED = ["daily_token_budget", "personal_monthly_token_budget", "max_sessions", "usage_today_tokens", "budget_blocked"];

describe("子会社 API: 外した予算と上限の項目", () => {
  it("作成と更新で旧の項目を送っても無視し、 応答に出さない", async () => {
    const { app } = makeApp();
    const created = await send(app, "POST", "/v1/subsidiaries", {
      name: "glab", platform: "discord", daily_token_budget: 1_000, personal_monthly_token_budget: 500_000, max_sessions: 3,
    });
    expect(created.status).toBe(201);
    for (const key of RETIRED) expect(created.body?.subsidiary).not.toHaveProperty(key);

    const id = String(created.body?.subsidiary?.id);
    const patched = await send(app, "PATCH", `/v1/subsidiaries/${id}`, {
      display_name: "GLAB", daily_token_budget: 2_000, personal_monthly_token_budget: 600_000, max_sessions: 5,
    });
    expect(patched.status).toBe(200);
    expect(patched.body?.subsidiary).toMatchObject({ display_name: "GLAB" });
    for (const key of RETIRED) expect(patched.body?.subsidiary).not.toHaveProperty(key);
  });

  it("子会社の表に日次の予算・個人の月間分・同時セッション上限の列を持たない (移行 180)", () => {
    const { db } = makeApp();
    const columns = (db.prepare(`PRAGMA table_info(subsidiaries)`).all() as Array<{ name: string }>).map((c) => c.name);
    expect(columns).not.toContain("daily_token_budget");
    expect(columns).not.toContain("personal_monthly_token_budget");
    expect(columns).not.toContain("max_sessions");
  });
});
