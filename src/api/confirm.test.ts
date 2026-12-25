import { describe, expect, it, vi } from "vitest";
import type { ConfirmService } from "../release/confirm-service.js";
import { confirmRouter } from "./confirm.js";

const ADMIN = "admin-token-value";
const INTERNAL = "internal-token-value";

function setup(adminActorToken: string | null = ADMIN) {
  const done = async () => ({ ok: true, message: "ok", runs: [] });
  const service = { list: vi.fn(async () => []), start: vi.fn(done), ok: vi.fn(done), ng: vi.fn(done) };
  const app = confirmRouter({ service: service as unknown as ConfirmService, adminActorToken, internalActorToken: INTERNAL });
  const post = (action: string, body: unknown, headers: Record<string, string> = {}) =>
    app.request(`/${action}`, { method: "POST", headers: { "content-type": "application/json", ...headers }, body: JSON.stringify(body) });
  return { app, service, post };
}

describe("confirmRouter", () => {
  it("start・ok・ng は、 トークンの無い要求を断り、 何も動かさない", async () => {
    const { service, post } = setup();
    for (const action of ["start", "ok", "ng"]) {
      const response = await post(action, { service: "rv", session_id: "discord:1" });
      expect(response.status).toBe(401);
      expect(await response.json()).toMatchObject({ error: "admin_token_required" });
      expect((await post(action, { service: "rv" }, { "x-concordia-admin-token": "wrong" })).status).toBe(403);
      expect((await post(action, { service: "rv", session_id: "discord:1" }, { "x-concordia-internal-token": "wrong" })).status).toBe(401);
    }
    expect(service.start).not.toHaveBeenCalled();
    expect(service.ok).not.toHaveBeenCalled();
    expect(service.ng).not.toHaveBeenCalled();
  });

  it("管理トークンの要求は、 本文の名乗りによらず admin-token として渡す", async () => {
    const { service, post } = setup();
    expect((await post("start", { service: "rv", session_id: "discord:1" }, { "x-concordia-admin-token": ADMIN })).status).toBe(200);
    expect(service.start).toHaveBeenCalledWith("rv", "admin-token");
  });

  it("Bot の要求は Discord の利用者として渡す。 管理トークンが無い構成でも使える", async () => {
    const { service, post } = setup(null);
    expect((await post("ok", { service: "rv", session_id: "discord:42" }, { "x-concordia-internal-token": INTERNAL })).status).toBe(200);
    expect(service.ok).toHaveBeenCalledWith("rv", "discord:42");
    expect((await post("ok", { service: "rv" }, { "x-concordia-admin-token": ADMIN })).status).toBe(403);
  });

  it("一覧は今までどおり読める", async () => {
    expect((await setup().app.request("/")).status).toBe(200);
  });
});
