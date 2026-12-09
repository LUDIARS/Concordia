import { afterEach, beforeEach, describe, expect, it } from "vitest";

import { makeTestApp, TEST_ADMIN_HEADERS, type TestAppEnv } from "./helpers/test-app.js";
import { capabilityAllowed } from "../src/staff/roles.js";

// 社員名簿 (役職権限登録リスト) の API と権限判定の回帰テスト。
// spec/feature/staff-roster.md。

describe("staff roster API", () => {
  let env: TestAppEnv;

  beforeEach(async () => { env = await makeTestApp(); });
  afterEach(() => { env.db.close(); });

  it("records LLM access as ヒラ社員 with the server profile name", async () => {
    await env.staff.touch({
      platform: "discord",
      platformUserId: "u1",
      displayName: "global-name",
      profileName: "サーバー表示名",
    });

    const member = await env.staff.find("discord", "u1");
    expect(member?.role).toBe("staff");
    expect(member?.profile_name).toBe("サーバー表示名");
    expect(member?.display_name).toBe("global-name");
  });

  it("never downgrades a role or clears a known name on re-access", async () => {
    await env.staff.upsertManual({
      platform: "discord",
      platformUserId: "u1",
      profileName: "初回名",
      role: "executive",
    });
    await env.staff.touch({ platform: "discord", platformUserId: "u1", profileName: "" });

    const member = await env.staff.find("discord", "u1");
    expect(member?.role).toBe("executive");
    expect(member?.profile_name).toBe("初回名");
  });

  it("GET /v1/staff returns members, counts and the capability legend", async () => {
    await env.staff.touch({ platform: "discord", platformUserId: "plain" });
    await env.staff.upsertManual({ platform: "discord", platformUserId: "boss", role: "executive" });

    const response = await env.app.request("/v1/staff");
    expect(response.status).toBe(200);
    const body = await response.json() as {
      members: Array<{ platform_user_id: string; role: string }>;
      counts: { discord: { staff: number; executive: number } };
      has_executive: boolean;
      capabilities: Array<{ capability: string; min_role: string }>;
    };
    expect(body.members).toHaveLength(2);
    expect(body.counts.discord.staff).toBe(1);
    expect(body.counts.discord.executive).toBe(1);
    expect(body.has_executive).toBe(true);
    expect(body.capabilities.find((c) => c.capability === "kill_switch")?.min_role).toBe("executive");
  });

  it("PATCH /v1/staff promotes an existing member", async () => {
    await env.staff.touch({ platform: "discord", platformUserId: "u1" });

    const response = await env.app.request("/v1/staff/discord/u1", {
      method: "PATCH",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ role: "manager", note: "スプリント担当" }),
    });
    expect(response.status).toBe(200);
    const member = (await env.staff.find("discord", "u1"))!;
    expect(member.role).toBe("manager");
    expect(member.note).toBe("スプリント担当");
    expect(capabilityAllowed(member.role, "session_spawn")).toBe(true);
    expect(capabilityAllowed(member.role, "kill_switch")).toBe(false);
  });

  it("PATCH /v1/staff rejects unknown roles and missing members", async () => {
    await env.staff.touch({ platform: "discord", platformUserId: "u1" });

    const badRole = await env.app.request("/v1/staff/discord/u1", {
      method: "PATCH",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ role: "ceo" }),
    });
    expect(badRole.status).toBe(400);

    const missing = await env.app.request("/v1/staff/discord/nope", {
      method: "PATCH",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ role: "manager" }),
    });
    expect(missing.status).toBe(404);
  });

  it("POST /v1/staff registers a member who has not spoken yet", async () => {
    const response = await env.app.request("/v1/staff", {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({
        platform: "discord",
        platform_user_id: "future",
        role: "manager",
      }),
    });
    expect(response.status).toBe(201);
    expect(await env.staff.roleOf("discord", "future")).toBe("manager");
  });

  it("DELETE /v1/staff removes the member so they fall back to ヒラ社員", async () => {
    await env.staff.upsertManual({ platform: "discord", platformUserId: "u1", role: "manager" });

    const response = await env.app.request("/v1/staff/discord/u1", { method: "DELETE", headers: TEST_ADMIN_HEADERS });
    expect(response.status).toBe(200);
    expect(await env.staff.roleOf("discord", "u1")).toBeNull();
    expect(capabilityAllowed(null, "merge_pr")).toBe(false);
    expect(capabilityAllowed(null, "converse")).toBe(true);
  });

  it("rejects roster writes without the admin token (401) or with a wrong one (403)", async () => {
    // 設計 v0.3 第 1 部 §6: AI セッションも loopback の口を呼べるので、 行為者の確認なしに名簿を変えさせない。
    await env.staff.touch({ platform: "discord", platformUserId: "u1" });
    const body = JSON.stringify({ role: "executive" });
    const missing = await env.app.request("/v1/staff/discord/u1", {
      method: "PATCH", headers: { "content-type": "application/json" }, body,
    });
    expect(missing.status).toBe(401);
    const wrong = await env.app.request("/v1/staff/discord/u1", {
      method: "PATCH", headers: { "content-type": "application/json", "x-concordia-admin-token": "wrong" }, body,
    });
    expect(wrong.status).toBe(403);
    const created = await env.app.request("/v1/staff", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ platform: "discord", platform_user_id: "x", role: "executive" }),
    });
    expect(created.status).toBe(401);
    const removed = await env.app.request("/v1/staff/discord/u1", { method: "DELETE" });
    expect(removed.status).toBe(401);
    expect(await env.staff.roleOf("discord", "u1")).toBe("staff");
    expect(await env.staff.roleOf("discord", "x")).toBeNull();
    // 読み取りは従来どおり。
    expect((await env.app.request("/v1/staff")).status).toBe(200);
  });

  it("rejects roster writes when no admin token is configured (fail-closed)", async () => {
    env.db.close();
    env = await makeTestApp({ adminActorToken: null });
    await env.staff.touch({ platform: "discord", platformUserId: "u1" });
    const response = await env.app.request("/v1/staff/discord/u1", {
      method: "PATCH",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ role: "executive" }),
    });
    expect(response.status).toBe(403);
    expect((await response.json() as { error: string }).error).toBe("admin_token_not_configured");
    expect(await env.staff.roleOf("discord", "u1")).toBe("staff");
  });

  it("counts capability holders per platform", async () => {
    await env.staff.touch({ platform: "discord", platformUserId: "plain" });
    await env.staff.upsertManual({ platform: "discord", platformUserId: "mgr", role: "manager" });
    await env.staff.upsertManual({ platform: "discord", platformUserId: "exec", role: "executive" });
    await env.staff.upsertManual({ platform: "slack", platformUserId: "s-mgr", role: "manager" });

    expect(await env.staff.countByCapability("discord", "merge_pr")).toBe(2);
    expect(await env.staff.countByCapability("discord", "kill_switch")).toBe(1);
    expect(await env.staff.countByCapability("slack", "kill_switch")).toBe(0);
  });
});
