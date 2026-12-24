// @vitest-environment jsdom
import "@testing-library/jest-dom/vitest";
import { cleanup, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "../lib/admin-token.js";
import { fakeServer, json, type Handlers } from "../test-server.js";
import { Dictionary } from "./Dictionary.js";

afterEach(() => {
  cleanup();
  storeAdminToken(null);
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

const summary = {
  id: "p1", siteId: "site-a", kind: "skill", key: "deploy-checklist", baseVersion: "v1", currentVersion: "v1", outdated: false, blockedBy: null as string | null,
  reason: "手順 3 が合っていない", sizeBytes: 10, state: "pending", proposedAt: "2026-12-24T00:00:00Z", decidedAt: null, decidedBy: null, note: null,
};
const detail = {
  ...summary, content: "一\n<b>三</b>",
  diff: { added: 1, removed: 1, coarse: false, lines: [{ op: "same", text: "一" }, { op: "remove", text: "二" }, { op: "add", text: "<b>三</b>" }] },
};
const ROOT = "/v1/dictionary-proposals";

function open(handlers: Handlers = {}, proposal: Record<string, unknown> = detail) {
  const server = fakeServer({
    [`GET ${ROOT}`]: () => json({ proposals: [{ ...summary, ...proposal }] }),
    [`GET ${ROOT}/p1`]: () => json({ proposal }),
    ...handlers,
  });
  render(<Dictionary />);
  return server;
}
const openFirst = async (user: ReturnType<typeof userEvent.setup>) => user.click(await screen.findByRole("button", { name: /deploy-checklist/ }));

describe("更新の提案", () => {
  it("差分を文字のまま見せ、確かめて、管理トークンを付けて採用する", async () => {
    const user = userEvent.setup();
    const confirm = vi.spyOn(window, "confirm").mockReturnValueOnce(false).mockReturnValue(true);
    storeAdminToken("admin");
    const server = open({ [`POST ${ROOT}/p1/accept`]: () => json({ ok: true }) });
    await openFirst(user);
    const diff = await screen.findByRole("region", { name: "今の辞書との差分" });
    expect([...diff.querySelectorAll("[data-op]")].map((line) => line.getAttribute("data-op"))).toEqual(["same", "remove", "add"]);
    expect(diff.querySelector("b")).toBeNull();
    expect(diff.textContent).toContain("<b>三</b>");
    await user.type(screen.getByRole("textbox", { name: "決めた人" }), "山田");
    await user.click(screen.getByRole("button", { name: "採用する" }));
    expect(server.of("POST", `${ROOT}/p1/accept`)).toHaveLength(0);
    await user.click(screen.getByRole("button", { name: "採用する" }));
    await waitFor(() => expect(server.of("POST", `${ROOT}/p1/accept`)).toHaveLength(1));
    expect(server.of("POST", `${ROOT}/p1/accept`)[0]).toMatchObject({ body: { actor: "山田" }, headers: { "x-concordia-admin-token": "admin" } });
    expect(confirm).toHaveBeenCalledTimes(2);
    await waitFor(() => expect(server.of("GET", ROOT)).toHaveLength(2));
  });

  it("古い版への提案は採用できず、断るには理由が要る", async () => {
    const user = userEvent.setup();
    const server = open({ [`POST ${ROOT}/p1/reject`]: () => json({ ok: true }) }, { ...detail, outdated: true, blockedBy: "base_version_outdated" });
    await openFirst(user);
    expect(await screen.findByText(/元にした版が今の辞書と違う/)).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "採用する" })).toBeDisabled();
    expect(screen.getByRole("button", { name: "断る" })).toBeDisabled();
    await user.type(screen.getByRole("textbox", { name: "ひとこと" }), "作り直して");
    await user.click(screen.getByRole("button", { name: "断る" }));
    await waitFor(() => expect(server.of("POST", `${ROOT}/p1/reject`)[0]?.body).toEqual({ reason: "作り直して" }));
  });

  it("辞書が断った理由と、名前が要ることを見せる", async () => {
    const user = userEvent.setup();
    vi.spyOn(window, "confirm").mockReturnValue(true);
    const answers = [json({ error: "invalid_body", detail: "body.actor: required" }, 400), json({ error: "dictionary_refused", reason: "too long" }, 422)];
    open({ [`POST ${ROOT}/p1/accept`]: () => answers.shift()! });
    await openFirst(user);
    await user.click(await screen.findByRole("button", { name: "採用する" }));
    expect(await screen.findByText("「決めた人」に名前を入れてください。")).toBeInTheDocument();
    await user.click(screen.getByRole("button", { name: "採用する" }));
    expect(await screen.findByText("辞書が受け付けませんでした: too long")).toBeInTheDocument();
  });

  it("管理トークンを入れると、付けて読み直す", async () => {
    const user = userEvent.setup();
    vi.stubGlobal("prompt", vi.fn(() => "typed"));
    const server = open({ [`GET ${ROOT}`]: ({ headers }) => json({ proposals: headers["x-concordia-admin-token"] === "typed" ? [summary] : [] }) });
    expect(await screen.findByText("見られる提案はありません。")).toBeInTheDocument();
    await user.click(screen.getByRole("button", { name: "管理トークンを入れる" }));
    expect(await screen.findByText("deploy-checklist")).toBeInTheDocument();
    expect(server.of("GET", ROOT)).toHaveLength(2);
  });
});

describe("配っている版", () => {
  it("最新の版と、拠点ごとの版を見せる", async () => {
    const user = userEvent.setup();
    const installs = { current: 1, outdated: 1, orphaned: 0, declined: 1, removed: 0 };
    const entry = (state: string, installed: number | null, declined: number | null, reason: string | null = null) =>
      ({ kind: "hook", name: "notify-end", state, installed_version: installed, declined_version: declined, declined_reason: reason });
    open({
      "GET /v1/dictionary": () => json({ items: [{ kind: "hook", name: "notify-end", version: 3, title: "終わりの知らせ", summary: "", executable: true, created_at: 1, installs }], withheld: [] }),
      "GET /v1/dictionary/installs": () => json({
        sites: [
          { site_id: "a", name: "甲の PC", items: [entry("current", 3, null)] },
          { site_id: "b", name: null, items: [entry("outdated", 2, null)] },
          { site_id: "c", name: "丙の PC", items: [entry("declined", null, 3, "今は要らない")] },
        ],
        no_reply: [{ site_id: "d", name: "丁の PC" }],
      }),
    });
    await user.click(screen.getByRole("button", { name: "配っている版" }));
    await user.click(await screen.findByRole("button", { name: /終わりの知らせ/ }));
    expect(screen.getByText("甲の PC: 最新 · 版 3")).toBeInTheDocument();
    expect(screen.getByText("b: 古い版 · 版 2")).toBeInTheDocument();
    expect(screen.getByText("丙の PC: 入れなかった · 版 3 (今は要らない)")).toBeInTheDocument();
    expect(screen.getByText("まだ何も返していない拠点: 丁の PC")).toBeInTheDocument();
  });
});
