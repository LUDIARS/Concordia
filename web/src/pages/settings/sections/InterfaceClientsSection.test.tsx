// @vitest-environment jsdom
import "@testing-library/jest-dom/vitest";
import { cleanup, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "../../../lib/admin-token.js";
import { fakeServer, json } from "../../../test-server.js";
import { InterfaceClientsSection } from "./InterfaceClientsSection.js";

afterEach(() => {
  cleanup();
  storeAdminToken(null);
  localStorage.clear();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

const PATH = "/v1/admin/interface-clients";
const client = { id: "cli_1", name: "手元の AI", grants: ["cards:read"], owner_user_id: null, created_at: 1, last_used_at: null, revoked_at: null as number | null };

describe("クライアントの鍵", () => {
  it("要る分だけを選んで作り、鍵は 1 度だけ見せて残さない", async () => {
    const user = userEvent.setup();
    storeAdminToken("admin");
    const clients: Array<typeof client> = [];
    const plain = `cc_${crypto.randomUUID()}`;
    const server = fakeServer({
      [`GET ${PATH}`]: () => json({ clients, groups: ["cards", "work"], enabled: true }),
      [`POST ${PATH}`]: () => { clients.push(client); return json({ client, token: plain }, 201); },
    });
    render(<InterfaceClientsSection />);
    await user.type(await screen.findByRole("textbox", { name: "鍵の名前" }), "手元の AI");
    expect(screen.getByRole("button", { name: "鍵を作る" })).toBeDisabled();
    await user.click(screen.getByRole("checkbox", { name: "cards:read" }));
    await user.click(screen.getByRole("checkbox", { name: "work:write" }));
    await user.click(screen.getByRole("button", { name: "鍵を作る" }));
    expect(await screen.findByText(plain)).toBeInTheDocument();
    expect(server.of("POST", PATH)[0]).toMatchObject({ body: { name: "手元の AI", grants: ["cards:read", "work:write"] }, headers: { "x-concordia-admin-token": "admin" } });
    expect(JSON.stringify({ ...localStorage, ...sessionStorage })).not.toContain(plain);
    await user.click(screen.getByRole("button", { name: "控えたので閉じる" }));
    expect(document.body.textContent).not.toContain(plain);
    expect(screen.getByRole("list", { name: "鍵の一覧" }).textContent).toContain("手元の AI");
  });

  it("失効は確かめてから送る", async () => {
    const user = userEvent.setup();
    vi.spyOn(window, "confirm").mockReturnValueOnce(false).mockReturnValue(true);
    let revoked: number | null = null;
    const server = fakeServer({
      [`GET ${PATH}`]: () => json({ clients: [{ ...client, revoked_at: revoked }], groups: ["cards"], enabled: true }),
      [`POST ${PATH}/cli_1/revoke`]: () => { revoked = 2; return json({ ok: true }); },
    });
    render(<InterfaceClientsSection />);
    await user.click(await screen.findByRole("button", { name: "失効させる" }));
    expect(server.of("POST", `${PATH}/cli_1/revoke`)).toHaveLength(0);
    await user.click(screen.getByRole("button", { name: "失効させる" }));
    await waitFor(() => expect(screen.queryByRole("button", { name: "失効させる" })).toBeNull());
    expect(server.of("POST", `${PATH}/cli_1/revoke`)).toHaveLength(1);
  });

  it("管理トークンが無ければ入力を求め、切ってあればそう見せる", async () => {
    const user = userEvent.setup();
    vi.stubGlobal("prompt", vi.fn(() => "typed"));
    fakeServer({ [`GET ${PATH}`]: ({ headers }) => headers["x-concordia-admin-token"] === "typed"
      ? json({ clients: [], groups: ["cards"], enabled: false }) : json({ error: "admin_token_required" }, 401) });
    render(<InterfaceClientsSection />);
    await user.click(await screen.findByRole("button", { name: "管理トークンを入れて読み込む" }));
    expect(await screen.findByText(/この Cc では切ってあります/)).toBeInTheDocument();
    expect(screen.queryByRole("button", { name: "鍵を作る" })).toBeNull();
  });
});
