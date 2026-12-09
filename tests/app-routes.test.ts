import { describe, expect, it } from "vitest";
import { makeTestApp } from "./helpers/test-app.js";

interface HonoRouteDump {
  method: string;
  path: string;
}

function routesOf(app: unknown): string[] {
  const routes = (app as { routes?: HonoRouteDump[] }).routes ?? [];
  return routes.map((r) => `${r.method} ${r.path}`).sort();
}

describe("app route registration modes", () => {
  it("mounts core, chat, and cost routes by default", async () => {
    const routes = routesOf((await makeTestApp()).app);
    expect(routes).toEqual(expect.arrayContaining([
      "GET /health",
      "GET /v1/sessions",
      "GET /v1/chat",
      "GET /v1/monitor",
      "GET /v1/taskflow/overview",
      "GET /v1/cost/overview",
      "GET /v1/admin/cost-budget",
      "POST /v1/admin/discord/start",
    ]));
  });

  it("omits chat routes when chatRoutes is disabled", async () => {
    const app = (await makeTestApp({ chatRoutes: false })).app;
    const routes = routesOf(app);
    expect(routes).toContain("GET /v1/sessions");
    expect(routes.some((r) => r.includes("/v1/chat"))).toBe(false);
    expect(routes.some((r) => r.includes("/v1/monitor"))).toBe(false);
    // The core discord-chat-relay admin API is independent of the Discord bot lifecycle routes.
    expect(routes.some((r) => r.includes("/v1/admin/discord/"))).toBe(false);
    expect((await app.request("/v1/chat")).status).toBe(404);
  });

  it("omits cost routes when costRoutes is disabled", async () => {
    const app = (await makeTestApp({ costRoutes: false })).app;
    const routes = routesOf(app);
    expect(routes).toContain("GET /v1/sessions");
    expect(routes.some((r) => r.includes("/v1/cost"))).toBe(false);
    expect(routes.some((r) => r.includes("/v1/cost-feed"))).toBe(false);
    expect(routes.some((r) => r.includes("/v1/admin/cost-budget"))).toBe(false);
    expect((await app.request("/v1/cost/overview")).status).toBe(404);
  });
});
