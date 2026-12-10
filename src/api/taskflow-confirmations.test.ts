import { Hono } from "hono";
import { expect, it, vi } from "vitest";
import { taskflowConfirmationsRouter } from "./taskflow-confirmations.js";

const origin = "https://cc.example.com";
const endpoint = `${origin}/sheet/2026-12-03/projects/1`;
const headers = { "content-type": "application/json", "sec-fetch-site": "same-origin", origin };
const choice = { taskId: "task", revision: "a".repeat(64), action: "problem", note: "表示が崩れる" };

function setup(role?: string) {
  const app = new Hono();
  if (role) app.use("*", async (c, next) => {
    c.set("concordiaWebIdentity", { userId: "user", projectKey: "cc", organizationId: "org", organizationRole: role, expiresAt: 10 });
    await next();
  });
  const submitConfirmations = vi.fn(async () => 1);
  app.route("/sheet", taskflowConfirmationsRouter({ checksheet: vi.fn(async () => null),
    confirmationPage: vi.fn(async () => []), submitConfirmations }, () => false));
  return { app, submitConfirmations };
}

it("accepts a fixed selection only from the same-origin administrator", async () => {
  const body = JSON.stringify({ selections: [choice] });
  for (const role of [undefined, "member"]) {
    const { app, submitConfirmations } = setup(role);
    expect((await app.request(endpoint)).status).toBe(403);
    expect((await app.request(endpoint, { method: "POST", headers, body })).status).toBe(403);
    expect(submitConfirmations).not.toHaveBeenCalled();
  }
  const { app, submitConfirmations } = setup("admin");
  expect((await app.request(endpoint, { method: "POST", headers: { ...headers, origin: "https://other.example.com" }, body })).status).toBe(403);
  expect((await app.request(endpoint, { method: "POST", headers: { ...headers, "sec-fetch-site": "same-site" }, body })).status).toBe(403);
  expect((await app.request(endpoint, { method: "POST", headers, body: JSON.stringify({ selections: [{ ...choice, note: "" }] }) })).status).toBe(400);
  expect(submitConfirmations).not.toHaveBeenCalled();
  const accepted = await app.request(endpoint, { method: "POST", headers, body });
  expect(accepted.status).toBe(202);
  expect(accepted.headers.get("Cache-Control")).toBe("no-store");
  expect(submitConfirmations).toHaveBeenCalledExactlyOnceWith("2026-12-03", 1, [choice], "web:org:user");
});
