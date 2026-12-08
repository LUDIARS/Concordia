import { Hono } from "hono";
import { describe, expect, it } from "vitest";
import { adminActorGuard } from "./admin-actor-guard.js";
import { legacyBudgetWriteNeedsAdmin, requireAdminForLegacyBudgetWrites } from "./legacy-budget-write-guard.js";

describe("旧の予算の口とオートループの書き込みの管理トークン (org-key-budget.md §2・D9)", () => {
  it("書き込みだけが対象。 読み出しと再開ボタンの口は対象外", () => {
    expect(legacyBudgetWriteNeedsAdmin("PUT", "/v1/usage-budgets/user/1")).toBe(true);
    expect(legacyBudgetWriteNeedsAdmin("DELETE", "/v1/usage-budgets/role-multipliers/r")).toBe(true);
    expect(legacyBudgetWriteNeedsAdmin("POST", "/v1/personal-budget/adjustments")).toBe(true);
    expect(legacyBudgetWriteNeedsAdmin("PUT", "/v1/personal-budget/people/p/monthly-limit")).toBe(true);
    expect(legacyBudgetWriteNeedsAdmin("PUT", "/v1/admin/auto-loop/Cc")).toBe(true);
    expect(legacyBudgetWriteNeedsAdmin("GET", "/v1/usage-budgets/check")).toBe(false);
    expect(legacyBudgetWriteNeedsAdmin("GET", "/v1/admin/auto-loop")).toBe(false);
    expect(legacyBudgetWriteNeedsAdmin("POST", "/v1/usage-budgets/suspensions/s1/resume")).toBe(false);
    expect(legacyBudgetWriteNeedsAdmin("PUT", "/v1/usage-budgets-other/x")).toBe(false);
  });

  it("ルートより前に置くと、 トークンの無い書き込みを 401 で断り、 読み出しは通す", async () => {
    const app = new Hono();
    requireAdminForLegacyBudgetWrites(app, adminActorGuard("tok"));
    app.put("/v1/admin/auto-loop/:code", (c) => c.json({ ok: true }));
    app.get("/v1/admin/auto-loop", (c) => c.json({ ok: true }));
    app.post("/v1/usage-budgets/suspensions/:id/resume", (c) => c.json({ ok: true }));
    expect((await app.request("/v1/admin/auto-loop/Cc", { method: "PUT" })).status).toBe(401);
    expect((await app.request("/v1/admin/auto-loop/Cc", { method: "PUT", headers: { "x-concordia-admin-token": "bad" } })).status).toBe(403);
    expect((await app.request("/v1/admin/auto-loop/Cc", { method: "PUT", headers: { "x-concordia-admin-token": "tok" } })).status).toBe(200);
    expect((await app.request("/v1/admin/auto-loop")).status).toBe(200);
    expect((await app.request("/v1/usage-budgets/suspensions/s1/resume", { method: "POST" })).status).toBe(200);
  });
});
