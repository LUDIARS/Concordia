// @vitest-environment jsdom
import "@testing-library/jest-dom/vitest";
import { cleanup, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "../../lib/admin-token.js";
import { fakeServer, json } from "../../test-server.js";
import { CardsPanel } from "../control/CardsPanel.js";
import type { ControlCardView } from "../control/controlApi.js";
import { NexusSettings } from "./NexusSettings.js";
import type { NexusSettingsSite } from "./nexus-settings-api.js";

afterEach(() => {
  cleanup();
  storeAdminToken(null);
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

const PATH = "/v1/nexus/settings";
const site = (extra: Partial<NexusSettingsSite> = {}): NexusSettingsSite => ({
  siteId: "site-a", siteName: "開発PC", ownerUserId: "user-a", revision: 1, approved: ["オートループの対象に、プロジェクト「Cc」を入れる"], approvedAt: "2026-12-29T00:00:00Z",
  receivedAt: "2026-12-29T01:00:00Z", canDecide: true,
  request: { requestId: "r-1", state: "waiting", since: "2026-12-29T01:00:00Z", added: ["オートループを動かす"], removed: ["使ってよいモデル「m-1」"] }, ...extra,
});
const serve = (sites: NexusSettingsSite[], more = {}) => fakeServer({ [`GET ${PATH}`]: () => json({ enabled: true, sites }), ...more });
const card: ControlCardView = {
  id: "c1", source_kind: "nexus-settings:site-a", card_kind: "human_judgment", summary: "Nexus「開発PC」の設定", human_action: null, session_id: null, project: null, link: null, state: "open",
  raised_at: 1, closed_at: null, priority: "normal", assignee: null, remind_at: null, reminder_text: null, card_group: null, triaged_by: null, owner_user_id: "user-a",
};

describe("Nexus の設定を認める", () => {
  it("足される物と外れる物を全部見せ、見ている変更の名前を付けて認める", async () => {
    const user = userEvent.setup();
    const server = serve([site()], { [`POST ${PATH}/site-a/approve`]: () => json({ ok: true, site: site({ request: null }) }) });
    render(<NexusSettings />);
    expect(await screen.findByText("オートループを動かす")).toBeInTheDocument();
    expect(screen.getByText("使ってよいモデル「m-1」")).toBeInTheDocument();
    expect(screen.getByText("オートループの対象に、プロジェクト「Cc」を入れる")).toBeInTheDocument();
    await user.click(screen.getByRole("button", { name: "認める" }));
    expect((await screen.findByRole("status")).textContent).toContain("認めました");
    expect(server.of("POST", `${PATH}/site-a/approve`).map((call) => call.body)).toEqual([{ requestId: "r-1" }]);
  });

  it("見ている間に変わっていれば、新しい中身に差し替えて、もう一度選んでもらう", async () => {
    const user = userEvent.setup();
    let current = site();
    const server = fakeServer({
      [`GET ${PATH}`]: () => json({ enabled: true, sites: [current] }),
      [`POST ${PATH}/site-a/approve`]: () => {
        current = site({ request: { ...site().request!, requestId: "r-2", added: ["スタンピードモードを使う"] } });
        return json({ error: "request_changed", site: current }, 409);
      },
    });
    render(<NexusSettings />);
    await user.click(await screen.findByRole("button", { name: "認める" }));
    expect((await screen.findByRole("alert")).textContent).toContain("中身が変わりました");
    expect(await screen.findByText("スタンピードモードを使う")).toBeInTheDocument();
    expect(screen.queryByText("オートループを動かす")).toBeNull();
    expect(server.of("POST", `${PATH}/site-a/approve`)).toHaveLength(1);
  });

  it("持ち主でない人にはボタンを出さず、断った変更は「認める」だけを出す", async () => {
    serve([site({ canDecide: false }), site({ siteId: "site-b", siteName: "ノートPC", request: { ...site().request!, state: "declined" } }), site({ siteId: "site-c", siteName: "無主", ownerUserId: null, canDecide: false })]);
    render(<NexusSettings />);
    const other = within(await screen.findByRole("region", { name: "開発PC の設定" }));
    expect(other.queryByRole("button", { name: "認める" })).toBeNull();
    expect(other.getByText(/持ち主本人だけが選べます/)).toBeInTheDocument();
    const declined = within(screen.getByRole("region", { name: "ノートPC の設定" }));
    expect(declined.getByRole("button", { name: "認める" })).toBeEnabled();
    expect(declined.queryByRole("button", { name: "断る" })).toBeNull();
    expect(within(screen.getByRole("region", { name: "無主 の設定" })).getByText(/だれも認められません/)).toBeInTheDocument();
  });

  it("取り消しは確かめてから送り、持ち主でない管理者は管理トークンを付ける", async () => {
    const user = userEvent.setup();
    const confirm = vi.spyOn(window, "confirm").mockReturnValueOnce(false).mockReturnValue(true);
    storeAdminToken("admin");
    const server = serve([site({ canDecide: false, request: null })], { [`POST ${PATH}/site-a/revoke`]: () => json({ ok: true, site: site() }) });
    render(<NexusSettings />);
    const button = await screen.findByRole("button", { name: "認めた分を全部取り消す" });
    await user.click(button);
    expect(server.of("POST", `${PATH}/site-a/revoke`)).toHaveLength(0);
    await user.click(button);
    await waitFor(() => expect(server.of("POST", `${PATH}/site-a/revoke`)).toHaveLength(1));
    expect(server.of("POST", `${PATH}/site-a/revoke`)[0]!.headers).toMatchObject({ "x-concordia-admin-token": "admin" });
    expect(confirm).toHaveBeenCalledTimes(2);
  });

  it("管制カードの中では、その拠点の変更だけを出し、断ると一覧を読み直す", async () => {
    const user = userEvent.setup();
    const reload = vi.fn();
    const server = serve([site(), site({ siteId: "site-b", siteName: "ノートPC" })], { [`POST ${PATH}/site-a/decline`]: () => json({ ok: true, site: site() }) });
    render(<CardsPanel openCards={{ data: { cards: [card] }, error: null, reconnecting: false, reload }} />);
    expect(await screen.findByText("オートループを動かす")).toBeInTheDocument();
    expect(screen.getAllByRole("button", { name: "認める" })).toHaveLength(1);
    expect(screen.queryByRole("button", { name: "認めた分を全部取り消す" })).toBeNull();
    await user.click(screen.getByRole("button", { name: "断る" }));
    await waitFor(() => expect(reload).toHaveBeenCalledTimes(1));
    expect(server.of("POST", `${PATH}/site-a/decline`)[0]!.body).toEqual({ requestId: "r-1" });
  });
});
