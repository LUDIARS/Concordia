import { describe, expect, it } from "vitest";
import { makeTestApp } from "../../tests/helpers/test-app.js";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { createPowerShellAudit } from "../db/powershell-audit.js";
import { powerShellAuditRouter } from "./powershell-audit.js";

async function seeded() {
  let at = 1_000;
  const audit = createPowerShellAudit(testDbPort(makeTestDb()), () => ++at);
  for (const actorId of ["first", "second"]) {
    await audit.record({
      actorPlatform: "discord", actorId, route: "slash", guildId: null, channelId: null, messageId: null,
      commandText: null, commandLength: 3, verdict: "blocked", blockCategories: ["secret_file", "secret_env"],
      status: "not_run", workingDir: null,
    });
  }
  return powerShellAuditRouter(audit);
}

describe("GET /v1/powershell/audit (CC-PSRUN-06)", () => {
  it("returns the newest entries first with their categories", async () => {
    const response = await (await seeded()).request("/audit?limit=1");
    expect(response.status).toBe(200);
    expect(await response.json()).toEqual({
      items: [expect.objectContaining({ actorId: "second", verdict: "blocked", blockCategories: ["secret_file", "secret_env"] })],
    });
  });

  it.each(["0", "201", "abc"])("rejects limit=%s", async (limit) => {
    expect((await (await seeded()).request(`/audit?limit=${limit}`)).status).toBe(400);
  });

  it("offers no way to execute a command over HTTP", async () => {
    const app = await seeded();
    expect((await app.request("/audit", { method: "POST" })).status).toBe(404);
    expect((await app.request("/run", { method: "POST" })).status).toBe(404);
  });
});

describe("reaction settings cannot loosen PowerShell (CC-PSRUN-01)", () => {
  const put = (env: Awaited<ReturnType<typeof makeTestApp>>, path: string, body: unknown) => env.app.request(path, {
    method: "PUT", headers: { "content-type": "application/json" }, body: JSON.stringify(body),
  });

  it.each([
    ["/v1/admin/reaction-mappings", { emoji: "👈", action: "memoria-note" }],
    ["/v1/admin/reaction-mappings", { emoji: "🔥", action: "powershell-run" }],
    ["/v1/admin/reaction-action-policies", { action: "powershell-run", capability: "none", subsidiary: true }],
    ["/v1/admin/reaction-skill-workflows", { emoji: "🙏", skill: "remaining-enumerate", mode: "inject" }],
  ])("rejects PUT %s %j", async (path, body) => {
    expect((await put(await makeTestApp(), path, body)).status).toBe(400);
  });
});
