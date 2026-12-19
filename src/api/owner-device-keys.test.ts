import { randomBytes } from "node:crypto";
import { describe, expect, it } from "vitest";
import { makeTestApp, TEST_ADMIN_HEADERS } from "../../tests/helpers/test-app.js";

describe("/v1/owner-device-keys HTTP API (CC-UL-INV-11/13)", () => {
  it("管理トークン無しの要求は 401/403 で拒否される", async () => {
    const env = await makeTestApp();
    expect((await env.app.request("/v1/owner-device-keys")).status).toBe(401);
    expect(
      (await env.app.request("/v1/owner-device-keys", {
        method: "POST",
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ name: "iPhone" }),
      })).status,
    ).toBe(401);

    const wrongHeaders = {
      "content-type": "application/json",
      "x-concordia-admin-token": randomBytes(16).toString("hex"),
    };
    expect((await env.app.request("/v1/owner-device-keys", { headers: wrongHeaders })).status).toBe(403);

    const unconfigured = await makeTestApp({ adminActorToken: null });
    expect((await unconfigured.app.request("/v1/owner-device-keys", { headers: TEST_ADMIN_HEADERS })).status).toBe(403);
  }, 30_000);

  it("発行時のみ平文を 1 回返し、一覧にはハッシュも平文も含めない。失効もできる", async () => {
    const env = await makeTestApp();
    const issueRes = await env.app.request("/v1/owner-device-keys", {
      method: "POST",
      headers: { "content-type": "application/json", ...TEST_ADMIN_HEADERS },
      body: JSON.stringify({ name: "iPhone 16 Pro" }),
    });
    expect(issueRes.status).toBe(201);
    expect(issueRes.headers.get("cache-control")).toBe("no-store");
    const issued = (await issueRes.json()) as {
      key: { id: string; name: string; issued_at: number; revoked_at: number | null; last_used_at: number | null };
      device_key: string;
    };
    expect(issued.key.name).toBe("iPhone 16 Pro");
    expect(issued.key.revoked_at).toBeNull();
    expect(issued.device_key.length).toBeGreaterThanOrEqual(32);

    const listRes = await env.app.request("/v1/owner-device-keys", { headers: TEST_ADMIN_HEADERS });
    expect(listRes.status).toBe(200);
    expect(listRes.headers.get("cache-control")).toBe("no-store");
    const listText = await listRes.text();
    expect(listText).not.toContain(issued.device_key);
    expect(listText).not.toContain("key_hash");
    const listBody = JSON.parse(listText) as { keys: Array<Record<string, unknown>> };
    expect(listBody.keys).toHaveLength(1);
    expect(Object.keys(listBody.keys[0]!).sort()).toEqual(["id", "issued_at", "last_used_at", "name", "revoked_at"]);

    const revokeRes = await env.app.request(`/v1/owner-device-keys/${issued.key.id}/revoke`, {
      method: "POST",
      headers: TEST_ADMIN_HEADERS,
    });
    expect(revokeRes.status).toBe(200);
    const revoked = (await revokeRes.json()) as { key: { revoked_at: number | null } };
    expect(revoked.key.revoked_at).toBeGreaterThan(0);

    const notFound = await env.app.request("/v1/owner-device-keys/odk_missing/revoke", {
      method: "POST",
      headers: TEST_ADMIN_HEADERS,
    });
    expect(notFound.status).toBe(404);
  }, 30_000);
});
