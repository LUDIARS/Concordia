import { afterEach, describe, expect, it, vi } from "vitest";
import { ADMIN_TOKEN_HEADER, readAdminToken, sendWithAdminToken, sendWrite, storeAdminToken } from "./admin-token.js";

function reply(status: number, error?: string): Response {
  return new Response(JSON.stringify(error ? { error } : { ok: true }), { status });
}

describe("sendWithAdminToken", () => {
  afterEach(() => storeAdminToken(null));

  it("覚えたトークンを付けて送る", async () => {
    storeAdminToken("saved");
    const send = vi.fn(async () => reply(200));
    const ask = vi.fn(() => "unused");
    expect((await sendWithAdminToken(send, ask)).status).toBe(200);
    expect(send).toHaveBeenCalledWith({ [ADMIN_TOKEN_HEADER]: "saved" });
    expect(ask).not.toHaveBeenCalled();
  });

  it("トークンが無いと返されたら入力を求め、 1 度だけ送り直す", async () => {
    const send = vi.fn()
      .mockResolvedValueOnce(reply(401, "admin_token_required"))
      .mockResolvedValueOnce(reply(200));
    const response = await sendWithAdminToken(send, () => "typed");
    expect(response.status).toBe(200);
    expect(send).toHaveBeenNthCalledWith(1, {});
    expect(send).toHaveBeenNthCalledWith(2, { [ADMIN_TOKEN_HEADER]: "typed" });
    expect(readAdminToken()).toBe("typed");
  });

  it("入力をキャンセルしたら最初の拒否を返し、 覚えていた値を捨てる", async () => {
    storeAdminToken("stale");
    const send = vi.fn(async () => reply(403, "admin_token_mismatch"));
    const response = await sendWithAdminToken(send, () => null);
    expect(response.status).toBe(403);
    expect(send).toHaveBeenCalledTimes(1);
    expect(readAdminToken()).toBeNull();
  });

  it("Cc 側でトークンが未設定なら入力を求めない", async () => {
    const send = vi.fn(async () => reply(403, "admin_token_not_configured"));
    const ask = vi.fn(() => "typed");
    expect((await sendWithAdminToken(send, ask)).status).toBe(403);
    expect(ask).not.toHaveBeenCalled();
  });
});

describe("sendWrite", () => {
  it("覚えている管理トークンを付けて送り、本文と見出しはそのまま渡す", async () => {
    storeAdminToken("saved");
    const fetched = vi.spyOn(globalThis, "fetch").mockResolvedValue(new Response("{}", { status: 200 }));
    await sendWrite("/v1/use-cases", { method: "POST", headers: { "content-type": "application/json" }, body: "{}" });
    expect(fetched).toHaveBeenCalledWith("/v1/use-cases", {
      method: "POST", body: "{}", headers: { "content-type": "application/json", [ADMIN_TOKEN_HEADER]: "saved" },
    });
    fetched.mockRestore();
  });
});
