// @vitest-environment jsdom
import "@testing-library/jest-dom/vitest";
import { cleanup, render, screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { storeAdminToken } from "../../lib/admin-token.js";
import { fakeServer, json } from "../../test-server.js";
import { CardAnswer } from "./CardAnswer.js";
import { CardsPanel } from "./CardsPanel.js";
import { answerForm, cardConversation } from "./card-answer.js";
import type { ControlCardView } from "./controlApi.js";

afterEach(() => {
  cleanup();
  storeAdminToken(null);
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

const card = (extra: Partial<ControlCardView>): ControlCardView => ({
  id: "c1", source_kind: "nexus-judgment:site-a", card_kind: "human_judgment", summary: "どちらにするか", human_action: null, session_id: "run/1",
  project: "Concordia", link: null, state: "open", raised_at: 1, closed_at: null, priority: "normal", assignee: null, remind_at: null,
  reminder_text: null, card_group: null, triaged_by: null, owner_user_id: "user-1", ...extra,
});
const PATH = "/v1/control/cards/c1/answer";

describe("答えられるカード", () => {
  it("出所で決める。閉じたカードと、口の無い出所には欄を出さない", () => {
    expect(answerForm(card({}))?.kind).toBe("text");
    expect(answerForm(card({ source_kind: "actio-triage:2026-12-24" }))?.kind).toBe("options");
    expect(answerForm(card({ owner_user_id: "nexus-site:site-a" }))?.kind).toBe("blocked");
    expect(answerForm(card({ state: "closed" }))).toBeNull();
    expect(answerForm(card({ source_kind: "human-command" }))).toBeNull();
    expect(cardConversation(card({}))).toBe("/chat/session/site-a/run%2F1");
    expect(cardConversation(card({ source_kind: "human-command" }))).toBeNull();
  });
});

describe("判断カードへの答え", () => {
  it("Nexus のカードは文で答え、確かめてから 1 度だけ送る", async () => {
    const user = userEvent.setup();
    const confirm = vi.spyOn(window, "confirm").mockReturnValueOnce(false).mockReturnValue(true);
    const server = fakeServer({ [`POST ${PATH}`]: () => json({ ok: true, answer_id: "a", answered_at: "2026-12-24T00:00:00Z" }, 201) });
    const onAnswered = vi.fn();
    render(<CardAnswer card={card({})} onAnswered={onAnswered} />);
    await user.type(screen.getByRole("textbox", { name: "カードへの答え" }), " 甲で進める ");
    await user.click(screen.getByRole("button", { name: "答える" }));
    expect(server.calls).toHaveLength(0);
    await user.click(screen.getByRole("button", { name: "答える" }));
    expect((await screen.findByRole("status")).textContent).toContain("答えを送りました: 甲で進める");
    expect(server.of("POST", PATH).map((call) => call.body)).toEqual([{ answer: "甲で進める" }]);
    expect(confirm).toHaveBeenCalledTimes(2);
    expect(onAnswered).toHaveBeenCalledTimes(1);
  });

  it("棚卸しのカードはボタンで答え、取り消す方だけ確かめる", async () => {
    const user = userEvent.setup();
    const confirm = vi.spyOn(window, "confirm").mockReturnValue(false);
    storeAdminToken("admin");
    const server = fakeServer({ [`POST ${PATH}`]: () => json({ ok: true, answer_text: "保留する" }) });
    render(<CardAnswer card={card({ source_kind: "actio-triage:2026-12-24", owner_user_id: null })} onAnswered={vi.fn()} />);
    await user.click(screen.getByRole("button", { name: "対象を cancelled にする" }));
    expect(confirm).toHaveBeenCalledTimes(1);
    expect(server.calls).toHaveLength(0);
    await user.click(screen.getByRole("button", { name: "保留する" }));
    await screen.findByRole("status");
    expect(confirm).toHaveBeenCalledTimes(1);
    expect(server.calls[0]).toMatchObject({ body: { answer: "保留する" }, headers: { "x-concordia-admin-token": "admin" } });
    expect(screen.getByRole("button", { name: "保留する" })).toBeDisabled();
  });

  it("オートループのカードは承認・条件付きの承認・断るで答え、渡す前に確かめる", async () => {
    const user = userEvent.setup();
    const confirm = vi.spyOn(window, "confirm").mockReturnValue(true);
    const server = fakeServer({ [`POST ${PATH}`]: () => json({ ok: true, decision: "approved" }) });
    const loop = card({ source_kind: "auto-loop:Cc", owner_user_id: null });
    const view = render(<CardAnswer key="a" card={loop} onAnswered={vi.fn()} />);
    await user.click(screen.getByRole("button", { name: "承認" }));
    await screen.findByRole("status");
    view.rerender(<CardAnswer key="b" card={loop} onAnswered={vi.fn()} />);
    await user.type(screen.getByRole("textbox", { name: "承認の条件" }), " 本番には出さない ");
    expect(screen.getByRole("button", { name: "断る" })).toBeDisabled();
    await user.click(screen.getByRole("button", { name: "条件付きで承認" }));
    await screen.findByRole("status");
    expect(confirm).toHaveBeenCalledTimes(2);
    view.rerender(<CardAnswer key="c" card={loop} onAnswered={vi.fn()} />);
    await user.click(screen.getByRole("button", { name: "断る" }));
    await screen.findByRole("status");
    expect(confirm).toHaveBeenCalledTimes(2);
    expect(server.of("POST", PATH).map((call) => call.body)).toEqual([{ answer: "承認" }, { answer: "承認: 本番には出さない" }, { answer: "断る" }]);
  });

  it("持ち主の無いオートループのカードは、管理トークンが無ければ入力を求める", async () => {
    const user = userEvent.setup();
    vi.spyOn(window, "confirm").mockReturnValue(true);
    vi.spyOn(window, "prompt").mockReturnValue("admin");
    const server = fakeServer({ [`POST ${PATH}`]: (call: { headers: Record<string, string> }) =>
      call.headers["x-concordia-admin-token"] ? json({ ok: true }) : json({ error: "admin_token_required" }, 401) });
    render(<CardAnswer card={card({ source_kind: "auto-loop:Cc", owner_user_id: null })} onAnswered={vi.fn()} />);
    await user.click(screen.getByRole("button", { name: "承認" }));
    await screen.findByRole("status");
    expect(server.of("POST", PATH)).toHaveLength(2);
  });

  it("答えられない人には理由を見せる", async () => {
    const user = userEvent.setup();
    vi.spyOn(window, "confirm").mockReturnValue(true);
    fakeServer({ [`POST ${PATH}`]: () => json({ error: "owner_only" }, 403) });
    const view = render(<CardAnswer card={card({})} onAnswered={vi.fn()} />);
    await user.type(screen.getByRole("textbox"), "はい");
    await user.click(screen.getByRole("button", { name: "答える" }));
    expect((await screen.findByRole("alert")).textContent).toContain("持ち主本人だけが答えられます");
    expect(screen.getByRole("textbox")).toHaveValue("はい");
    view.rerender(<CardAnswer key="b" card={card({ owner_user_id: "nexus-site:site-a" })} onAnswered={vi.fn()} />);
    expect(screen.getByText(/拠点の持ち主が Cc に登録されていない/)).toBeInTheDocument();
    expect(screen.queryByRole("textbox")).toBeNull();
  });

  it("カードの一覧では、答えられるカードにだけ欄を出し、ほかは回答先へのリンクのまま", () => {
    const cards = [card({}), card({ id: "c2", source_kind: "human-command", owner_user_id: null, session_id: "s2", link: "/sessions/s2" })];
    render(<CardsPanel openCards={{ data: { cards }, error: null, reconnecting: false, reload: vi.fn() }} />);
    expect(screen.getAllByRole("group", { name: "カードに答える" })).toHaveLength(1);
    expect(screen.getByRole("link", { name: "回答する" }).getAttribute("href")).toBe("/sessions/s2");
    expect(screen.getAllByRole("link", { name: "セッション" }).map((link) => link.getAttribute("href"))).toEqual(["/chat/session/site-a/run%2F1", "/sessions/s2"]);
  });
});
