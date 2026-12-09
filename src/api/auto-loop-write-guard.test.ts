import { Hono } from "hono";
import { describe, expect, it } from "vitest";
import { adminActorGuard } from "./admin-actor-guard.js";
import { autoLoopWriteNeedsAdmin, requireAdminForAutoLoopWrites } from "./auto-loop-write-guard.js";

describe("オートループの書き込みの管理トークン (org-key-budget.md §2・D9)", () => {
  it("オートループの書き込みだけが対象。 読み出しとほかの口は対象外", () => {
    expect(autoLoopWriteNeedsAdmin("PUT", "/v1/admin/auto-loop/Cc")).toBe(true);
    expect(autoLoopWriteNeedsAdmin("POST", "/v1/admin/auto-loop")).toBe(true);
    expect(autoLoopWriteNeedsAdmin("GET", "/v1/admin/auto-loop")).toBe(false);
    expect(autoLoopWriteNeedsAdmin("PUT", "/v1/admin/auto-loop-other/x")).toBe(false);
    expect(autoLoopWriteNeedsAdmin("PUT", "/v1/usage-budgets/user/1")).toBe(false);
  });

  it("ルートより前に置くと、 トークンの無い書き込みを 401 で断り、 読み出しは通す", async () => {
    const app = new Hono();
    requireAdminForAutoLoopWrites(app, adminActorGuard("tok"));
    app.put("/v1/admin/auto-loop/:code", (c) => c.json({ ok: true }));
    app.get("/v1/admin/auto-loop", (c) => c.json({ ok: true }));
    expect((await app.request("/v1/admin/auto-loop/Cc", { method: "PUT" })).status).toBe(401);
    expect((await app.request("/v1/admin/auto-loop/Cc", { method: "PUT", headers: { "x-concordia-admin-token": "bad" } })).status).toBe(403);
    expect((await app.request("/v1/admin/auto-loop/Cc", { method: "PUT", headers: { "x-concordia-admin-token": "tok" } })).status).toBe(200);
    expect((await app.request("/v1/admin/auto-loop")).status).toBe(200);
  });
});
