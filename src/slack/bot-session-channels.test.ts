import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterAll, afterEach, beforeAll, describe, expect, it, vi } from "vitest";
import type { WebClient } from "@slack/web-api";
import type { SocketModeClient } from "@slack/socket-mode";
import { makeTestDb } from "../../tests/helpers/db.js";
import { makeSlackConfigRepo } from "../db/slack-config-repo.js";
import type { ChatReadModel } from "../platform/chat-read-model.js";
import { writeCustomWorkflows } from "../platform/reaction-workflow.js";
import { eventBus } from "../events.js";
import { startSlackBot } from "./bot.js";

let tempDir = "";
let customWorkflowsPath = "";

beforeAll(async () => {
  tempDir = await mkdtemp(join(tmpdir(), "concordia-slack-session-channels-"));
  customWorkflowsPath = join(tempDir, "custom-reaction-workflows.json");
  await writeCustomWorkflows(customWorkflowsPath, [{
    kind: "skill",
    emoji: "👍",
    skill: "impl",
    mode: "inject",
    cwd: "repo",
    action: "start-impl",
  }]);
});

afterAll(async () => {
  await rm(tempDir, { recursive: true, force: true });
});

interface FakeSocket {
  handlers: Map<string, (payload: never) => Promise<void> | void>;
  on: ReturnType<typeof vi.fn>;
  start: ReturnType<typeof vi.fn>;
  disconnect: ReturnType<typeof vi.fn>;
}

function makeSocket(): FakeSocket {
  const handlers = new Map<string, (payload: never) => Promise<void> | void>();
  return {
    handlers,
    on: vi.fn((name: string, handler: (payload: never) => Promise<void> | void) => { handlers.set(name, handler); }),
    start: vi.fn(async () => {}),
    disconnect: vi.fn(async () => {}),
  };
}

function makeWeb() {
  let channelSequence = 0;
  return {
    auth: { test: vi.fn(async () => ({ user_id: "BOT" })) },
    conversations: {
      create: vi.fn(async ({ name }: { name: string }) => ({ channel: { id: `C${++channelSequence}`, name } })),
      list: vi.fn(async () => ({ channels: [] })),
      setTopic: vi.fn(async () => ({ ok: true })),
      setPurpose: vi.fn(async () => ({ ok: true })),
      archive: vi.fn(async () => ({ ok: true })),
      history: vi.fn(async () => ({ messages: [] })),
      canvases: {
        create: vi.fn(async ({ title }: { title?: string }) => ({ canvas_id: title === "Cc Sessions" ? "CANVAS-SESSIONS" : "CANVAS-COST" })),
      },
    },
    chat: {
      postMessage: vi.fn(async (_args: Record<string, unknown>) => ({ ts: `${Date.now()}.1` })),
      update: vi.fn(async (_args: Record<string, unknown>) => ({ ok: true })),
      delete: vi.fn(async (_args: Record<string, unknown>) => ({ ok: true })),
      postEphemeral: vi.fn(async (_args: Record<string, unknown>) => ({ ok: true })),
    },
    canvases: { edit: vi.fn(async () => ({ ok: true })) },
    reactions: { add: vi.fn(async (_args: Record<string, unknown>) => ({ ok: true })) },
    users: { info: vi.fn(async ({ user }: { user: string }) => ({ user: { name: user } })) },
    views: {
      update: vi.fn(async () => ({ ok: true })),
      open: vi.fn(async () => ({ ok: true })),
    },
    functions: {
      completeSuccess: vi.fn(async () => ({ ok: true })),
      completeError: vi.fn(async () => ({ ok: true })),
    },
  };
}

function makeReadModel(): ChatReadModel {
  return {
    getChatMessage: () => null,
    getWorkflowTarget: () => null,
    getLatestWorkflowTargetForSession: () => null,
    getLatestWorkflowTargetForChannel: () => null,
    getSessionRelayState: (sessionId) => ({
      sessionId,
      provider: "codex-cli",
      repoPath: "E:/repo",
      activeRepos: [],
      branch: "feat/test",
      status: "active",
      currentTask: "Slack channel routing",
      roleLabel: "実装",
      delegationEmoji: null,
      delegationRunId: null,
      delegationParentSessionId: null,
      model: "gpt",
      subsidiaryId: null,
      endedAt: null,
      effortLevel: null,
      fastMode: null,
    }),
    getSessionCardState: (sessionId, status, poem) => ({
      who: "実装 / 雑用係",
      emoji: null,
      provider: "codex-cli",
      model: "gpt",
      effortLevel: "high",
      currentTask: "Slack channel routing",
      shortId: sessionId.slice(0, 8),
      status,
      poem: poem ?? null,
    }),
    getEndedSessionPoem: () => "done",
    listSlackSessionIndex: () => [],
    getSessionStatusSnapshot: async () => null,
    getSessionPromptEvent: () => null,
    getSessionTitleEvent: () => null,
    getMonitorSnapshot: async () => ({ generatedAt: 0, activeCount: 0, orgCostLines: [], channelCostLines: [] }),
    getPrQueueSnapshot: () => ({ content: "" }),
    getCostSnapshot: async () => ({ markdown: "# Cost", codexRate: { used5h: null, reset5hAt: null }, claudeUsage: null }),
    isSessionActive: () => true,
    isCodexSession: () => false,
  };
}

/** 持ち主として配線する Slack ユーザー (owner-principal.ts)。 */
const OWNER = "UOWNER01";

/** 許可リストの相手 (別アカウントのセッションでだけ保留を飛ばせる)。 */
const TRUSTED = "UTRUST01";

async function startHarness(
  archiveDelayMin = 30,
  reactionWorkflowEnabled = false,
  sessionAccount?: (sessionId: string) => "personal" | "separate",
) {
  const db = makeTestDb();
  const web = makeWeb();
  const socket = makeSocket();
  const platform = await startSlackBot({
    db,
    readModel: makeReadModel(),
    slackConfigRepo: makeSlackConfigRepo(db),
    concordiaUrl: "http://concordia.test",
    env: {
      enabled: true,
      botToken: "xoxb-test",
      appToken: "xapp-test",
      channelId: "HUB",
      archiveDelayMin,
      archiveDelayInvalid: false,
    },
    runHeadless: async () => ({ ok: true, stdout: "ok", exit_code: 0, stderr: "", duration_ms: 1 }),
    reactionWorkflowEnabled,
    customWorkflowsPath,
    isReactionWorkflowUserAllowed: () => reactionWorkflowEnabled,
    isOwnerUser: (userId) => userId === OWNER,
    // セッションへの発言の保留 (conversation-hold.md): 既存の発言者 U1 も持ち主として配線する。
    inputAuthority: (_platform, userId) => (userId === OWNER || userId === "U1" ? "owner" : userId === TRUSTED ? "trusted" : "other"),
    ...(sessionAccount ? { sessionAccount } : {}),
    webClient: web as unknown as WebClient,
    socketClient: socket as unknown as SocketModeClient,
  });
  if (!platform) throw new Error("Slack platform did not start");
  return { platform, web, socket, db };
}

afterEach(() => {
  vi.unstubAllGlobals();
});

describe("Slack bot session-per-channel", () => {
  it("posts session egress at channel top level without thread_ts", async () => {
    const { platform, web } = await startHarness();
    await platform.ensureSessionSurface("session-1");
    await platform.postToSession({ sessionId: "session-1", text: "relay", authorLabel: "Agent" });

    const relay = web.chat.postMessage.mock.calls
      .map(([args]) => args as Record<string, unknown>)
      .find((args) => args.text === "relay");
    expect(relay).toMatchObject({ channel: "C1", text: "relay" });
    expect(relay).not.toHaveProperty("thread_ts");
    expect(web.conversations.create).toHaveBeenCalledWith(expect.objectContaining({ is_private: false }));
    await platform.stop();
    const createCount = web.conversations.create.mock.calls.length;
    eventBus.emit({ type: "session.started", session_id: "after-stop", provider: "codex-cli", repo_path: "E:/repo", branch: null, ts: 1 });
    await new Promise<void>((resolve) => setImmediate(resolve));
    expect(web.conversations.create).toHaveBeenCalledTimes(createCount);
  });

  it("routes mapped and Hub top-level messages while ignoring thread replies", async () => {
    const fetchMock = vi.fn(async (_input: Parameters<typeof fetch>[0], _init?: Parameters<typeof fetch>[1]) => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const { platform, socket } = await startHarness();
    await platform.ensureSessionSurface("session-1");
    const message = socket.handlers.get("message");
    if (!message) throw new Error("message handler missing");
    const ack = vi.fn(async () => {});

    await message({ event: { type: "message", channel: "C1", user: "U1", ts: "1", text: "inject" }, ack } as never);
    await message({ event: { type: "message", channel: "HUB", user: "U1", ts: "2", text: "consult" }, ack } as never);
    await message({ event: { type: "message", channel: "C1", user: "U1", ts: "3", thread_ts: "1", text: "ignored" }, ack } as never);

    expect(fetchMock).toHaveBeenCalledTimes(2);
    expect(String(fetchMock.mock.calls[0][0])).toContain("/v1/sessions/session-1/inject");
    expect(String(fetchMock.mock.calls[1][0])).toContain("/v1/chat");
    await platform.stop();
  });

  it("reacts ✅ to an accepted Slack instruction once the session moves", async () => {
    const fetchMock = vi.fn(async () => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const { platform, web, socket } = await startHarness();
    await platform.ensureSessionSurface("session-1");
    const message = socket.handlers.get("message");
    if (!message) throw new Error("message handler missing");

    await message({ event: { type: "message", channel: "C1", user: "U1", ts: "10.1", text: "inject" }, ack: vi.fn(async () => {}) } as never);
    // inject が届いただけでは付けない。
    expect(web.reactions.add).not.toHaveBeenCalled();

    const progress = {
      type: "session.message" as const, target_session_id: "session-1", op: "create" as const, ts: 2,
      message: {
        id: 1, session_id: "session-1", ts: 2, edited_ts: null, author_type: "assistant" as const, author_label: "AI",
        author_platform: null, content: "考え中", embeds: null, components: null, attachments: null,
        reference_id: null, metadata: null, dedupe_key: null,
      },
    };
    eventBus.emit(progress);
    eventBus.emit(progress);
    await vi.waitFor(() => expect(web.reactions.add).toHaveBeenCalledWith({ channel: "C1", timestamp: "10.1", name: "white_check_mark" }));
    expect(web.reactions.add).toHaveBeenCalledTimes(1);
    await platform.stop();
  });

  it("does not react when the Slack instruction failed to inject", async () => {
    vi.stubGlobal("fetch", vi.fn(async () => new Response("{}", { status: 500 })));
    const { platform, web, socket } = await startHarness();
    await platform.ensureSessionSurface("session-1");
    const message = socket.handlers.get("message");
    if (!message) throw new Error("message handler missing");

    await message({ event: { type: "message", channel: "C1", user: "U1", ts: "11.1", text: "inject" }, ack: vi.fn(async () => {}) } as never);
    eventBus.emit({ type: "session.event", session_id: "session-1", kind: "prompt", ts: 3 } as never);
    await new Promise<void>((resolve) => setImmediate(resolve));
    expect(web.reactions.add).not.toHaveBeenCalled();
    await platform.stop();
  });

  it("starts standalone emoji workflows only in dedicated session channels", async () => {
    const fetchMock = vi.fn(async () => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const { platform, web, socket } = await startHarness(30, true);
    await platform.ensureSessionSurface("session-1");
    web.chat.postMessage.mockClear();
    const message = socket.handlers.get("message");
    if (!message) throw new Error("message handler missing");
    const ack = vi.fn(async () => {});

    await message({ event: { type: "message", channel: "C1", user: "U1", ts: "1", text: "📲" }, ack } as never);
    await vi.waitFor(() => expect(web.chat.postMessage).toHaveBeenCalledWith(expect.objectContaining({
      channel: "C1",
      text: expect.stringContaining("受け付けました"),
    })));

    web.chat.postMessage.mockClear();
    await message({ event: { type: "message", channel: "HUB", user: "U1", ts: "2", text: "📲" }, ack } as never);
    expect(web.chat.postMessage).not.toHaveBeenCalled();
    expect(fetchMock).toHaveBeenCalledTimes(1);
    await platform.stop();
  });

  it("preserves Slack provenance on an active-session inject workflow", async () => {
    const { platform, socket } = await startHarness(30, true);
    await platform.ensureSessionSurface("session-1");
    const message = socket.handlers.get("message");
    if (!message) throw new Error("message handler missing");
    const captured: Array<Record<string, unknown>> = [];
    const unsubscribe = eventBus.subscribe((event) => {
      if (
        event.type === "session.inject" &&
        event.target_session_id === "session-1" &&
        event.source === "reaction-workflow" &&
        event.provenance?.platform === "slack"
      ) {
        captured.push(event as unknown as Record<string, unknown>);
      }
    });
    try {
      await message({
        event: { type: "message", channel: "C1", user: "U1", ts: "1", text: "👍" },
        ack: vi.fn(async () => {}),
      } as never);
      await vi.waitFor(() => expect(captured).toHaveLength(1));
      // 👍 は OK の予約語 (2026-09-29)。 fixture の「👍 → impl スキル」割り当てより優先される。
      expect(captured[0]).toMatchObject({
        source: "reaction-workflow",
        provenance: {
          kind: "reaction-workflow",
          action: "ok",
          platform: "slack",
          emoji: "👍",
          sourceMessageId: "C1:1",
          actorId: "U1",
        },
      });
    } finally {
      unsubscribe();
      await platform.stop();
    }
  });

  it("starts reaction workflows only in dedicated session channels", async () => {
    const { platform, web, socket } = await startHarness(30, true);
    await platform.ensureSessionSurface("session-1");
    web.chat.postMessage.mockClear();
    const reactionAdded = socket.handlers.get("reaction_added");
    if (!reactionAdded) throw new Error("reaction_added handler missing");
    const ack = vi.fn(async () => {});

    await reactionAdded({
      event: { user: "U1", reaction: "memo", item: { type: "message", channel: "C1", ts: "1" } },
      ack,
    } as never);
    await vi.waitFor(() => expect(web.chat.postMessage).toHaveBeenCalledWith(expect.objectContaining({
      channel: "C1",
      text: expect.stringContaining("受け付けました"),
    })));

    web.chat.postMessage.mockClear();
    await reactionAdded({
      event: { user: "U1", reaction: "memo", item: { type: "message", channel: "HUB", ts: "2" } },
      ack,
    } as never);
    expect(web.chat.postMessage).not.toHaveBeenCalled();
    await platform.stop();
  });

  it("resolves question actions by channel mapping and archives ended sessions", async () => {
    const fetchMock = vi.fn(async (_input: Parameters<typeof fetch>[0], _init?: Parameters<typeof fetch>[1]) => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const { platform, web, socket } = await startHarness(0);
    await platform.ensureSessionSurface("session-1");
    await platform.postQuestion({ target_session_id: "session-1", question_id: 9, question: "Proceed?", options: ["Yes"] });
    const interactive = socket.handlers.get("interactive");
    if (!interactive) throw new Error("interactive handler missing");

    await interactive({
      body: {
        type: "block_actions",
        user: { id: OWNER },
        channel: { id: "C1" },
        message: { ts: "question-ts" },
        actions: [{ action_id: "cc_answer:9:0" }],
      },
      ack: vi.fn(async () => {}),
    } as never);
    expect(String(fetchMock.mock.calls.at(-1)?.[0])).toContain("/v1/sessions/session-1/answer-question");

    eventBus.emit({ type: "session.ended", session_id: "session-1", ts: 100 });
    await vi.waitFor(() => expect(web.conversations.archive).toHaveBeenCalledWith({ channel: "C1" }));
    await platform.stop();
  });

  it.each([
    { label: "a non-owner", user: { id: "UOTHER01" } },
    { label: "an unknown presser", user: undefined },
  ])("does not let $label answer an AI question", async ({ user }) => {
    const fetchMock = vi.fn(async () => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const { platform, web, socket } = await startHarness(0);
    await platform.ensureSessionSurface("session-1");
    const interactive = socket.handlers.get("interactive");
    if (!interactive) throw new Error("interactive handler missing");
    for (const actionId of ["cc_answer:9:0", "cc_answer_other:9"]) {
      await interactive({
        body: { type: "block_actions", user, trigger_id: "t1", channel: { id: "C1" }, message: { ts: "q" }, actions: [{ action_id: actionId }] },
        ack: vi.fn(async () => {}),
      } as never);
    }
    expect(fetchMock).not.toHaveBeenCalled();
    expect(web.views.open).not.toHaveBeenCalled();
    if (user) {
      expect(web.chat.postEphemeral).toHaveBeenCalledWith(expect.objectContaining({ user: user.id, text: expect.stringContaining("持ち主だけ") }));
    }
    await platform.stop();
  });

  it("rejects a free-text answer submitted by a non-owner", async () => {
    const fetchMock = vi.fn(async () => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const { platform, socket } = await startHarness(0);
    const interactive = socket.handlers.get("interactive");
    if (!interactive) throw new Error("interactive handler missing");
    const ack = vi.fn(async () => {});
    await interactive({
      body: {
        type: "view_submission",
        user: { id: "UOTHER01" },
        view: {
          callback_id: "concordia_question_other",
          private_metadata: JSON.stringify({ session_id: "session-1", question_id: 9 }),
          state: { values: { question_other_block: { question_other_text: { value: "yes" } } } },
        },
      },
      ack,
    } as never);
    expect(fetchMock).not.toHaveBeenCalled();
    expect(ack).toHaveBeenCalledWith(expect.objectContaining({ response_action: "errors" }));
    await platform.stop();
  });

  it("cancels the pending archive when a session resumes before it fires (session.started after session.ended)", async () => {
    // 継続レビュー指摘 (slack/bot.ts:457): archive 予約後にセッションが再開したら
    // 予約を取り消さないと、 まだ活動中のチャンネルが sweep で誤って archive される。
    // archiveDelayMin>0 (既定30分) で schedule() が即時 sweep しないようにし、
    // その間に resume (session.started) が来たケースを再現する。
    const { platform, web, socket, db } = await startHarness();
    const { makeSlackSessionChannelsRepo } = await import("./session-channels-repo.js");
    const channels = makeSlackSessionChannelsRepo(db);
    await platform.ensureSessionSurface("session-1");
    void socket; // ハンドラは使わないが harness の型を揃えるため参照だけ保持

    eventBus.emit({ type: "session.ended", session_id: "session-1", ts: 100 });
    await vi.waitFor(() => expect(channels.findBySessionId("session-1")?.archive_due_at).not.toBeNull());

    eventBus.emit({ type: "session.started", session_id: "session-1", provider: "codex-cli", repo_path: "E:/repo", branch: null, ts: 101 });
    await vi.waitFor(() => expect(channels.findBySessionId("session-1")?.archive_due_at).toBeNull());

    expect(web.conversations.archive).not.toHaveBeenCalled();
    await platform.stop();
  });
});

// 会話の保留と採用 (spec/feature/conversation-hold.md、 設計 第 4.1 章・決定 D8)。
describe("Slack のセッションへの発言の保留と採用", () => {
  async function harnessWithMessage(sessionAccount?: (sessionId: string) => "personal" | "separate") {
    const fetchMock = vi.fn(async (_input: Parameters<typeof fetch>[0], _init?: Parameters<typeof fetch>[1]) => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const harness = await startHarness(30, false, sessionAccount);
    await harness.platform.ensureSessionSurface("session-1");
    const message = harness.socket.handlers.get("message");
    if (!message) throw new Error("message handler missing");
    const send = (event: Record<string, unknown>) => message({ event: { type: "message", channel: "C1", ...event }, ack: vi.fn(async () => {}) } as never);
    const injectCalls = () => fetchMock.mock.calls.filter(([url]) => String(url).includes("/inject"));
    const threadReplies = () => harness.web.chat.postMessage.mock.calls
      .map(([args]) => args as Record<string, unknown>)
      .filter((args) => typeof args.thread_ts === "string");
    return { ...harness, send, injectCalls, threadReplies };
  }

  it("holds a message from someone who is not the owner and replies in its thread", async () => {
    const { platform, send, injectCalls, threadReplies } = await harnessWithMessage();
    await send({ user: "UOTHER01", ts: "20.1", text: "これを消して" });
    expect(injectCalls()).toHaveLength(0);
    expect(threadReplies()).toEqual([expect.objectContaining({ channel: "C1", thread_ts: "20.1", text: expect.stringContaining("保留しました") })]);
    await platform.stop();
  });

  it("holds a trusted person's message in a personal-contract session but delivers it in a separate-account session (D8)", async () => {
    const personal = await harnessWithMessage();
    await personal.send({ user: TRUSTED, ts: "21.1", text: "確認して" });
    expect(personal.injectCalls()).toHaveLength(0);
    await personal.platform.stop();

    const separate = await harnessWithMessage(() => "separate");
    await separate.send({ user: TRUSTED, ts: "21.2", text: "確認して" });
    expect(separate.injectCalls()).toHaveLength(1);
    await separate.platform.stop();
  });

  it("delivers the held text in a data frame as the owner's instruction when the owner replies 採用 in the thread", async () => {
    const { platform, send, injectCalls } = await harnessWithMessage();
    await send({ user: "UOTHER01", ts: "22.1", text: "README を直して" });
    await send({ user: OWNER, ts: "22.2", thread_ts: "22.1", text: "採用" });

    expect(injectCalls()).toHaveLength(1);
    const body = JSON.parse(String((injectCalls()[0][1] as RequestInit).body)) as { text: string; source: string };
    expect(body.source).toBe(`slack:${OWNER}:22.2`);
    expect(body.text).toContain("slack:UOTHER01");
    expect(body.text).toContain("<<<採用した発言 ここから>>>\nREADME を直して\n<<<採用した発言 ここまで>>>");
    // 採用は 1 回だけ。 2 回目は見つからない。
    await send({ user: OWNER, ts: "22.3", thread_ts: "22.1", text: "採用" });
    expect(injectCalls()).toHaveLength(1);
    await platform.stop();
  });

  it("drops the held message when the owner replies 破棄, and ignores 採用 from someone else", async () => {
    const { platform, send, injectCalls, threadReplies } = await harnessWithMessage();
    await send({ user: "UOTHER01", ts: "23.1", text: "依頼" });
    await send({ user: "UOTHER02", ts: "23.2", thread_ts: "23.1", text: "採用" });
    expect(injectCalls()).toHaveLength(0);
    await send({ user: OWNER, ts: "23.3", thread_ts: "23.1", text: "破棄" });
    await send({ user: OWNER, ts: "23.4", thread_ts: "23.1", text: "採用" });
    expect(injectCalls()).toHaveLength(0);
    expect(threadReplies().map((args) => args.text)).toEqual(expect.arrayContaining([
      expect.stringContaining("破棄しました"),
      expect.stringContaining("見つかりません"),
    ]));
    await platform.stop();
  });
});
