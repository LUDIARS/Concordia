// @vitest-environment jsdom
import "@testing-library/jest-dom/vitest";
import { cleanup, render, screen, waitFor, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { MemoryRouter, Route, Routes } from "react-router-dom";
import { afterEach, describe, expect, it, vi } from "vitest";
import { fakeServer, json, type Handlers } from "../test-server.js";
import { Chat } from "./Chat.js";

afterEach(() => {
  cleanup();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
  localStorage.clear();
  sessionStorage.clear();
});

const session = { site_id: "site-a", run_id: "run/1", title: "受け口を直す", project: "Concordia", provider: "claude", state: "active", connected: true, observed_at: 1 };
const ready = { available: true, reason: null, sites: [{ site_id: "site-a", connected: true }] };
const at = 1_798_765_432_000;
const page = (messages: unknown[], extra = {}) => ({ status: "live", closed_reason: null, state: "active", cursor: "c1", reset: false, truncated: false, messages, ...extra });
const RUN = "/v1/chat/sessions/site-a/run%2F1";
const RUN_PAGE = "/chat/session/site-a/run%2F1";

function open(path: string, handlers: Handlers) {
  const server = fakeServer({
    "GET /v1/chat/assistant": () => json(ready),
    "GET /v1/chat/sessions": () => json({ items: [session] }),
    ...handlers,
  });
  render(
    <MemoryRouter initialEntries={[path]}>
      <Routes>
        {["/chat", "/chat/session/:site/:run"].map((route) => <Route key={route} path={route} element={<Chat />} />)}
      </Routes>
    </MemoryRouter>,
  );
  return server;
}

describe("会話の相手の一覧", () => {
  it("2 種類の相手を並べ、使えない理由を 1 行で出す", async () => {
    open("/chat", {
      "GET /v1/chat/assistant": () => json({ error: "assistant_chat_disabled" }, 503),
      "GET /v1/chat/sessions": () => json({ error: "sign_in_required" }, 403),
    });
    expect(await screen.findByText(/Cc の AI との会話は、この Cc では使えません/)).toBeInTheDocument();
    expect(await screen.findByText("サインインした画面から使えます。")).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "新しい会話" })).toBeDisabled();
  });

  it("つながっていない拠点のセッションを示し、Cc の AI の使えない理由も出す", async () => {
    open("/chat", {
      "GET /v1/chat/assistant": () => json({ available: false, reason: "site_offline", sites: [{ site_id: "site-a", connected: false }] }),
      "GET /v1/chat/sessions": () => json({ items: [{ ...session, connected: false }] }),
    });
    expect(await screen.findByText(/自分の Nexus がつながっていない/)).toBeInTheDocument();
    expect((await screen.findByRole("link", { name: /受け口を直す/ })).textContent).toContain("Nexus とつながっていません");
  });
});

describe("Cc の AI との会話", () => {
  it("題の無い会話を、開いた時刻で見分ける。様子も出す", async () => {
    const chat = { ...session, title: null, project: null, provider: null, assistant: true, observed_at: null };
    open("/chat", {
      "GET /v1/chat/sessions": () => json({ items: [
        { ...chat, run_id: "chat-1", state: "open", opened_at: new Date(2026, 11, 30, 23, 5).toISOString() },
        { ...chat, run_id: "chat-2", state: "unknown", opened_at: null },
      ] }),
    });
    const list = await screen.findByRole("region", { name: "Cc の AI" });
    const rows = (await within(list).findAllByRole("link")).map((link) => link.textContent);
    expect(rows[0]).toContain("12/30 23:05 に開いた会話");
    expect(rows[0]).toContain("開いています");
    expect(rows[1]).toContain("Cc の AI との会話");
    expect(rows[1]).toContain("様子が分かりません");
  });

  it.each([
    ["not_supported", /切ってあるか、AI を起動できていません/],
    ["start_failed", /AI を起動できませんでした/],
    ["まだ知らない語", /会話を開けませんでした/],
  ])("Nexus が断った理由 %s を、普通の言葉で出す", async (reason, text) => {
    const user = userEvent.setup();
    const server = open("/chat", {
      [`POST ${OPEN}`]: ({ body }) => {
        const id = (body as { request_id: string }).request_id;
        server.handlers[`GET /v1/chat/requests/${id}`] = () => json({ request_id: id, kind: "open", result: "rejected", reason, site_id: "site-a", run_id: null });
        return json({ request_id: id, result: "pending" }, 202);
      },
    });
    await press(user);
    expect(await screen.findByText(text)).toBeInTheDocument();
  });

  const OPEN = "/v1/chat/assistant/sessions";
  const TALK = "/v1/chat/sessions/site-a/chat-1";
  const press = async (user: ReturnType<typeof userEvent.setup>) => {
    await waitFor(() => expect(screen.getByRole("button", { name: "新しい会話" })).toBeEnabled());
    await user.click(screen.getByRole("button", { name: "新しい会話" }));
  };

  it("Nexus に開いてもらい、開けたらその会話へ移って送る", async () => {
    const user = userEvent.setup();
    const answers = [{ result: "pending" }, { result: "accepted", site_id: "site-a", run_id: "chat-1" }];
    let opened = false;
    let messages: unknown[] = [];
    const server = open("/chat", {
      "GET /v1/chat/sessions": () => json({ items: opened ? [{ ...session, run_id: "chat-1", title: null, assistant: true }, session] : [session] }),
      [`POST ${OPEN}`]: ({ body }) => {
        const id = (body as { request_id: string }).request_id;
        server.handlers[`GET /v1/chat/requests/${id}`] = () => {
          const answer = answers.shift() ?? { result: "accepted" };
          opened = answer.result === "accepted";
          return json({ request_id: id, kind: "open", reason: null, ...answer });
        };
        return json({ request_id: id, result: "pending" }, 202);
      },
      [`GET ${TALK}`]: () => json(page(messages, { reset: true })),
      [`POST ${TALK}/messages`]: ({ body }) => {
        messages = [
          { id: "1", rev: 1, seq: 1, role: "user", text: "今の作業は？", created_at: at },
          { id: "2", rev: 1, seq: 2, role: "assistant", text: "**3 件**です <script>x</script> ![p](https://evil.example/p.png)", created_at: at },
        ];
        return json({ request_id: (body as { request_id: string }).request_id, result: "accepted" }, 202);
      },
    });
    await press(user);
    expect(await screen.findByRole("button", { name: "開いています…" })).toBeDisabled();
    const talk = await screen.findByRole("region", { name: "Cc の AI との会話" }, { timeout: 4_000 });
    expect(within(talk).getByText(/人がカードで承認するまで始まりません/)).toBeInTheDocument();
    const box = within(talk).getByRole("textbox", { name: "メッセージ" });
    await waitFor(() => expect(box).toBeEnabled());
    await user.type(box, "今の作業は？");
    await user.click(screen.getByRole("button", { name: "送信" }));
    expect(await screen.findByText("3 件", undefined, { timeout: 4_000 })).toBeInTheDocument();
    expect(document.querySelector("script, img")).toBeNull();
    expect(server.of("POST", OPEN).map((call) => call.body)).toEqual([{ request_id: expect.any(String) }]);
    // Cc の AI との会話と、ほかの動いているセッションは分けて並べる
    expect(within(screen.getByRole("region", { name: "Cc の AI" })).getAllByRole("link")).toHaveLength(1);
    expect(within(screen.getByRole("region", { name: "動いているセッション" })).getAllByRole("link")).toHaveLength(1);
    expect(JSON.stringify({ ...localStorage, ...sessionStorage })).not.toContain("今の作業は");
  });

  it("開けなかった理由を出して、また押せる。届いたか分からないときの押し直しは同じ印を使う", async () => {
    const user = userEvent.setup();
    const posts = [() => { throw new TypeError("network"); }, () => json({ result: "pending" }, 202), () => json({ error: "too_many_sessions" }, 429)];
    const server = open("/chat", {
      [`POST ${OPEN}`]: ({ body }) => {
        const id = (body as { request_id: string }).request_id;
        server.handlers[`GET /v1/chat/requests/${id}`] = () => json({ request_id: id, kind: "open", result: "unknown", reason: "no_answer", site_id: "site-a", run_id: null });
        return posts.shift()!();
      },
    });
    await press(user);
    expect(await screen.findByText(/開けたか分かりません/)).toBeInTheDocument();
    await press(user);
    expect(await screen.findByText(/まだ対応していないかもしれません/)).toBeInTheDocument();
    await press(user);
    expect(await screen.findByText(/開きすぎています/)).toBeInTheDocument();
    const ids = server.of("POST", OPEN).map((call) => (call.body as { request_id: string }).request_id);
    expect(ids[1]).toBe(ids[0]);
    expect(ids[2]).not.toBe(ids[1]);
  });
});

describe("動いているセッションとの会話", () => {
  it("印の後だけを読み足し、同じ文は新しい方に直す", async () => {
    const pages = [
      page([{ id: "a", rev: 1, seq: 1, role: "assistant", text: "始めま", created_at: at }], { reset: true, cursor: "c1", truncated: true }),
      page([{ id: "a", rev: 2, seq: 1, role: "assistant", text: "始めました", created_at: at }], { cursor: "c2" }),
    ];
    const server = open(RUN_PAGE, { [`GET ${RUN}`]: () => json(pages.shift() ?? page([], { cursor: "c2" })) });
    expect(await screen.findByText("始めま")).toBeInTheDocument();
    expect(await screen.findByText("始めました", undefined, { timeout: 4_000 })).toBeInTheDocument();
    expect(screen.queryByText("始めま")).toBeNull();
    expect(server.of("GET", RUN).slice(0, 2).map((call) => call.url)).toEqual([RUN, `${RUN}?after=c1`]);
  });

  it("文を送り、届いたか分からないときはそう見せて、送り直さない", async () => {
    const user = userEvent.setup();
    const server = open(RUN_PAGE, {
      [`GET ${RUN}`]: () => json(page([])),
      [`POST ${RUN}/messages`]: ({ body }) => json({ request_id: (body as { request_id: string }).request_id, result: "pending" }, 202),
    });
    const box = await screen.findByRole("textbox", { name: "メッセージ" });
    await waitFor(() => expect(box).toBeEnabled());
    await user.type(box, "テストも足して");
    await user.click(screen.getByRole("button", { name: "送信" }));
    // 結果の口が 404 = Cc が覚えていない
    const list = await screen.findByRole("list", { name: "送った物の様子" });
    await waitFor(() => expect(list.textContent).toContain("届いたか分かりません"));
    expect(list.textContent).toContain("テストも足して");
    expect(server.of("POST", `${RUN}/messages`)).toHaveLength(1);
    await user.click(within(list).getByRole("button", { name: "閉じる" }));
    expect(screen.queryByRole("list", { name: "送った物の様子" })).toBeNull();
  });

  it("質問に選択肢か文で答え、答えた後は押せない", async () => {
    const user = userEvent.setup();
    const ask = (id: string, role: string, options: string[], multiple: boolean, seq: number) =>
      ({ id, rev: 1, seq, role, text: `${id} の質問`, created_at: at, prompt: { id: `p-${id}`, options, multiple, answered: false } });
    const server = open(RUN_PAGE, {
      [`GET ${RUN}`]: () => json(page([ask("一", "permission", ["許可", "拒否"], false, 1), ask("二", "question", ["甲", "乙", "丙"], true, 2), ask("三", "question", [], false, 3)])),
      [`POST ${RUN}/replies`]: ({ body }) => json({ request_id: (body as { request_id: string }).request_id, result: "accepted" }, 202),
    });
    const permission = await screen.findByRole("article", { name: "許可の確認" });
    await waitFor(() => expect(within(permission).getByRole("button", { name: "許可" })).toBeEnabled());
    await user.click(within(permission).getByRole("button", { name: "許可" }));
    expect(await within(permission).findByText("答えました: 許可")).toBeInTheDocument();
    expect(within(permission).queryByRole("button")).toBeNull();
    const [many, free] = screen.getAllByRole("article", { name: "質問" });
    await user.click(within(many!).getByRole("checkbox", { name: "丙" }));
    await user.click(within(many!).getByRole("checkbox", { name: "甲" }));
    await user.click(within(many!).getByRole("button", { name: "選んだ物で答える" }));
    await user.type(within(free!).getByRole("textbox", { name: "文で答える" }), " あとで ");
    await user.click(within(free!).getByRole("button", { name: "この文で答える" }));
    await within(free!).findByText("答えました: あとで");
    expect(server.of("POST", `${RUN}/replies`).map((call) => call.body)).toEqual([
      { request_id: expect.any(String), prompt_id: "p-一", choices: [0] },
      { request_id: expect.any(String), prompt_id: "p-二", choices: [0, 2] },
      { request_id: expect.any(String), prompt_id: "p-三", text: "あとで" },
    ]);
  });

  it("断られた答えは理由を出して、また答えられる", async () => {
    const user = userEvent.setup();
    open(RUN_PAGE, {
      [`GET ${RUN}`]: () => json(page([{ id: "q", rev: 1, seq: 1, role: "question", text: "どうする", created_at: at, prompt: { id: "p", options: ["はい"], multiple: false, answered: false } }])),
      [`POST ${RUN}/replies`]: () => json({ request_id: "r", result: "rejected", reason: "busy" }, 202),
    });
    const yes = await screen.findByRole("button", { name: "はい" });
    await waitFor(() => expect(yes).toBeEnabled());
    await user.click(yes);
    expect(await screen.findByText("セッションが忙しく、断られました。")).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "はい" })).toBeEnabled();
  });

  it("「止める」はすぐ、「終える」は確かめてから送る", async () => {
    const user = userEvent.setup();
    const confirm = vi.spyOn(window, "confirm").mockReturnValueOnce(false).mockReturnValueOnce(true);
    const server = open(RUN_PAGE, {
      [`GET ${RUN}`]: () => json(page([])),
      [`POST ${RUN}/control`]: () => json({ request_id: "r", result: "accepted" }, 202),
    });
    const stop = await screen.findByRole("button", { name: "止める" });
    await waitFor(() => expect(stop).toBeEnabled());
    await user.click(stop);
    expect(confirm).not.toHaveBeenCalled();
    await user.click(screen.getByRole("button", { name: "終える" }));
    await user.click(screen.getByRole("button", { name: "終える" }));
    expect(server.of("POST", `${RUN}/control`).map((call) => (call.body as { action: string }).action)).toEqual(["interrupt", "end"]);
  });

  it("対応していない・終わった・つながらないときは、理由を出して送れなくする", async () => {
    open(RUN_PAGE, { [`GET ${RUN}`]: () => json(page([], { status: "closed", closed_reason: "ended" })) });
    expect(await screen.findByText(/このセッションは終わりました/)).toBeInTheDocument();
    expect(screen.getByRole("textbox", { name: "メッセージ" })).toBeDisabled();
    cleanup();
    open(RUN_PAGE, { [`GET ${RUN}`]: () => json(page([], { status: "unsupported" })) });
    expect(await screen.findByText(/この Nexus は会話に対応していません/)).toBeInTheDocument();
    cleanup();
    open(RUN_PAGE, { [`GET ${RUN}`]: () => json({ error: "site_offline" }, 503) });
    const talk = await screen.findByRole("region", { name: "セッションとの会話" });
    expect(await within(talk).findByText(/Nexus とつながっていません/)).toBeInTheDocument();
    expect(screen.getByRole("button", { name: "止める" })).toBeDisabled();
  });

  it("別の画面へ離れると読むのをやめる", async () => {
    const server = open(RUN_PAGE, { [`GET ${RUN}`]: () => json(page([])) });
    await waitFor(() => expect(screen.getByRole("textbox", { name: "メッセージ" })).toBeEnabled());
    cleanup();
    const before = server.calls.length;
    await new Promise((resolve) => setTimeout(resolve, 1_800));
    expect(server.calls).toHaveLength(before);
  });
});
