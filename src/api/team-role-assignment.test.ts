import { describe, expect, it, vi } from "vitest";
import { makeTestApp } from "../../tests/helpers/test-app.js";
import type { AssignTeamRole } from "../team-role-assignments/assign.js";
import type { WebSsoGate } from "../web-sso/http-gate.js";

const body = { role_name: "Clicker", action: "add", discord_user_ids: ["123456789012345678"], reason: "運用確認" };

async function fixture() {
  const assignTeamRole = vi.fn<AssignTeamRole>(async () => ({ role_id: "role", dry_run: false, results: [] }));
  const webSso: WebSsoGate = {
    decide: async (header) => header("authorization") === "authorized-admin"
      ? { kind: "allow", session: { userId: "admin-id", projectKey: "cc", organizationId: "hq", organizationRole: "admin", expiresAt: 1 } }
      : { kind: "deny", status: 401, reason: "login required" },
    close: () => undefined,
  };
  const { app, teams } = await makeTestApp({ webSso, assignTeamRole });
  const team = await teams.create({ name: "Clickers", slug: "clickers" });
  return { app, assignTeamRole, path: `/v1/teams/${team.id}`, team };
}

describe("team role assignments HTTP", () => {
  it("shares the existing administrator gate with team PATCH", async () => {
    const { app, path, assignTeamRole } = await fixture();
    expect((await app.request(path, { method: "PATCH", body: JSON.stringify({ name: "Changed" }) })).status).toBe(401);
    expect((await app.request(`${path}/role-assignments`, { method: "POST", body: JSON.stringify(body) })).status).toBe(401);
    expect(assignTeamRole).not.toHaveBeenCalled();
  });

  it("uses the authenticated administrator identity and validates a 50-member maximum", async () => {
    const { app, path, team, assignTeamRole } = await fixture();
    const perform = (value: object) => app.request(`${path}/role-assignments`, {
      method: "POST", body: JSON.stringify(value), headers: { authorization: "authorized-admin", "content-type": "application/json" },
    });
    expect((await perform({ ...body, discord_user_ids: Array(51).fill(body.discord_user_ids[0]) })).status).toBe(400);
    expect((await perform({ ...body, discord_user_ids: ["氏名"] })).status).toBe(400);
    expect((await perform({ ...body, actor: "spoofed" })).status).toBe(400);
    expect(assignTeamRole).not.toHaveBeenCalled();
    expect((await perform(body)).status).toBe(200);
    expect(assignTeamRole).toHaveBeenCalledExactlyOnceWith({ teamId: team.id, actor: { source: "http", id: "cernere:admin-id" }, request: body });
  });
});
