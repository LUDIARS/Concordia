import type { Guild } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import { makeDiscordMessageMapRepo, makeDiscordSessionChannelsRepo } from "../db/discord-repo.js";
import { makeSessionMessageDeliveryRepo } from "../db/session-message-delivery-repo.js";
import type { SessionMessagePayload } from "../shared/session-message-types.js";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import type { DiscordConfigSnapshot } from "./config.js";
import { handleEvent, isActiveRelayTarget, isCcInjectEcho, isChatRelayTarget, isTurnEndMessage, trustedDiscordChannelId, type EgressDeps } from "./egress.js";
import type { WebhookPool } from "./webhook-pool.js";

describe("trustedDiscordChannelId", () => {
  it("accepts a matching session channel and rejects a mismatch", () => {
    expect(trustedDiscordChannelId({ explicitChannelId: "c1", sessionId: "s1", sessionChannelId: "c1", forceMeta: false })).toBe("c1");
    expect(trustedDiscordChannelId({ explicitChannelId: "c2", sessionId: "s1", sessionChannelId: "c1", forceMeta: false })).toBeNull();
  });

  it("accepts a ready private channel with or without a session (CC-PRIVCH-INV-03)", () => {
    expect(trustedDiscordChannelId({
      explicitChannelId: "p1", sessionId: null, sessionChannelId: null, forceMeta: false, isReadyPrivateChannel: true,
    })).toBe("p1");
    expect(trustedDiscordChannelId({
      explicitChannelId: "p1", sessionId: "s1", sessionChannelId: "c1", forceMeta: false, isReadyPrivateChannel: true,
    })).toBe("p1");
    expect(trustedDiscordChannelId({
      explicitChannelId: "p1", sessionId: null, sessionChannelId: null, forceMeta: false, isReadyPrivateChannel: false,
    })).toBeNull();
  });
});

describe("isActiveRelayTarget", () => {
  it("requires an active Discord surface while allowing the teardown grace window", () => {
    expect(isActiveRelayTarget("active", "active")).toBe(true);
    expect(isActiveRelayTarget("lost", "active")).toBe(false);
    expect(isActiveRelayTarget("ended", "active", 1_784_719_990, 1_784_720_000)).toBe(true);
  });
});

describe("isChatRelayTarget", () => {
  it("requires an active session surface, while allowing sessionless meta posts", () => {
    expect(isChatRelayTarget("s1", "active", "active")).toBe(true);
    expect(isChatRelayTarget(null, null, null)).toBe(true);
  });
});

describe("handleEvent chat.posted relay", () => {
  it("routes Genius messages to the dedicated meta channel", async () => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    webhooks.getForChannel.mockResolvedValue({ id: "wh-genius" });
    deps.layout = {
      ...deps.layout,
      metaChannels: { genius: "ch-genius" },
    } as DiscordConfigSnapshot;
    deps.readModel = {
      ...deps.readModel,
      getChatMessage: () => ({
        id: 42,
        channel: "genius",
        sessionId,
        authorLabel: "Genius",
        text: "Need one more fact",
        metadata: {},
      }),
    } as EgressDeps["readModel"];

    handleEvent(deps, {
      type: "chat.posted",
      message_id: 42,
      channel: "genius",
      author_label: "Genius",
      session_id: sessionId,
      ts: 100,
      is_actionable: false,
      scope: "world",
    });
    await flushEgress();

    expect(webhooks.getForChannel).toHaveBeenCalledWith("ch-genius");
    expect(webhooks.getForSession).not.toHaveBeenCalled();
    expect(webhooks.send).toHaveBeenCalledWith(
      { id: "wh-genius" },
      expect.objectContaining({ content: "Need one more fact", allowedMentions: { parse: [] } }),
    );
  });

  it("permits only valid explicitly supplied Discord mentions", async () => {
    const { deps, webhooks } = makeSessionMessageDeps();
    webhooks.getForChannel.mockResolvedValue({ id: "wh-system" });
    deps.layout = {
      ...deps.layout,
      metaChannels: { system: "ch-system" },
    } as DiscordConfigSnapshot;
    deps.readModel = {
      ...deps.readModel,
      getChatMessage: () => ({
        id: 43,
        channel: "system",
        sessionId: null,
        authorLabel: "Concordia inbox",
        text: "@everyone needs review",
        metadata: {},
      }),
    } as EgressDeps["readModel"];

    handleEvent(deps, {
      type: "chat.posted",
      message_id: 43,
      channel: "system",
      author_label: "Concordia inbox",
      session_id: null,
      ts: 100,
      is_actionable: false,
      mention_user_ids: {
        discord: ["123456789012345678", "bad> @everyone"],
        slack: ["U12345678"],
      },
    });
    await flushEgress();

    expect(webhooks.send).toHaveBeenCalledWith(
      { id: "wh-system" },
      expect.objectContaining({
        content: "<@123456789012345678> @everyone needs review",
        allowedMentions: { parse: [], users: ["123456789012345678"] },
      }),
    );
  });
});

describe("handleEvent session.message relay", () => {
  it("clears an existing working post after session loss without posting new late output", async () => {
    const {deps,webhooks,deliveryRepo,sessionId} = makeSessionMessageDeps();
    deps.readModel = {getSessionRelayState:()=>({sessionId,provider:"claude-code",status:"lost"})} as never;
    await deliveryRepo.put({message_id:78,platform:"discord",external_id:"status-post",ts:1});
    const fields = {author_type:"system" as const,metadata:{response_turn:true,turn_status:"interrupted"},content:"interrupted"};
    handleEvent(deps,sessionMessage(sessionId,"update",{...fields,id:78}));
    handleEvent(deps,sessionMessage(sessionId,"update",{...fields,id:79}));
    await flushEgress();
    expect(webhooks.editForSession).toHaveBeenCalledWith(sessionId,"status-post","interrupted");
    expect(webhooks.send).not.toHaveBeenCalled();
  });
  it("serializes fast start/end updates into one Discord status post", async () => {
    const {deps,webhooks,sessionId} = makeSessionMessageDeps();
    deps.relayOutputPolicy = () => ({intermediate:false,injectTranscript:false});
    const fields = {id:77,author_type:"system" as const,metadata:{response_turn:true}};
    handleEvent(deps,sessionMessage(sessionId,"create",{...fields,content:"working"}));
    handleEvent(deps,sessionMessage(sessionId,"update",{...fields,content:"completed"}));
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledTimes(1);
    expect(webhooks.editForSession).toHaveBeenCalledWith(sessionId,expect.any(String),"completed");
  });
  it.each([
    { author_type: "assistant" as const, metadata: { phase: "final_answer" }, turnEnd: true },
    { author_type: "summary" as const, metadata: null, turnEnd: true },
    { author_type: "assistant" as const, metadata: { phase: "commentary" }, turnEnd: false },
  ])("relays original text without a Cc heading and keeps turn completion: %j", async ({ turnEnd, ...fields }) => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    const posted = vi.fn();
    deps.onSessionMessagePosted = posted;
    handleEvent(deps, sessionMessage(sessionId, "create", { ...fields, content: "result" }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({
      content: "result",
      allowedMentions: { parse: [] },
    }));
    expect(posted).toHaveBeenCalledOnce();
    expect(posted).toHaveBeenCalledWith({ sessionId, completion: false, turnEnd });
  });

  it.each([
    "FINAL ANSWER\nAI自身が書いた見出し",
    " 𝑭𝑰𝑵𝑨𝑳 𝑨𝑵𝑺𝑾𝑬𝑹 \n\nAI自身の原文",
    "\n本文のFINAL ANSWERと𝑭𝑰𝑵𝑨𝑳 𝑨𝑵𝑺𝑾𝑬𝑹\n",
  ])("preserves identical wording and line breaks in the AI text: %j", async (content) => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    handleEvent(deps, sessionMessage(sessionId, "create", { content, metadata: { phase: "final_answer" } }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({ content }));
  });

  it("keeps the attachment fallback and deduplicates final delivery and its callback", async () => {
    const { deps, webhooks, deliveryRepo, sessionId } = makeSessionMessageDeps();
    const posted = vi.fn();
    deps.onSessionMessagePosted = posted;
    const ev = sessionMessage(sessionId, "create", { id: 91, content: "", metadata: { phase: "final_answer" } });
    handleEvent(deps, ev);
    await flushEgress();
    handleEvent(deps, ev);
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledOnce();
    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({ content: "(attachment)", allowedMentions: { parse: [] } }));
    expect(await deliveryRepo.findExternalId(91, "discord")).toBe("discord-1");
    expect(posted).toHaveBeenCalledOnce();
    expect(posted).toHaveBeenCalledWith({ sessionId, completion: false, turnEnd: true });
  });

  it("edits a delivered final answer without a heading and keeps the turn-end callback", async () => {
    const { deps, webhooks, deliveryRepo, sessionId } = makeSessionMessageDeps();
    const posted = vi.fn();
    deps.onSessionMessagePosted = posted;
    await deliveryRepo.put({ message_id: 92, platform: "discord", external_id: "prior-final", ts: 1 });
    handleEvent(deps, sessionMessage(sessionId, "update", { id: 92, author_type: "summary", content: "FINAL ANSWER\n訂正" }));
    await flushEgress();
    expect(webhooks.editForSession).toHaveBeenCalledWith(sessionId, "prior-final", "FINAL ANSWER\n訂正");
    expect(webhooks.send).not.toHaveBeenCalled();
    expect(posted).toHaveBeenCalledWith({ sessionId, completion: false, turnEnd: true });
  });
  it("creates a Discord post and records its delivery id", async () => {
    const { deps, webhooks, deliveryRepo, sessionId } = makeSessionMessageDeps();
    handleEvent(deps, sessionMessage(sessionId, "create", { id: 7, content: "hello" }));
    await flushEgress();

    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({
      content: "hello",
      allowedMentions: { parse: [] },
    }));
    expect(await deliveryRepo.findExternalId(7, "discord")).toBe("discord-1");
  });

  it("edits a previously delivered message for an update", async () => {
    const { deps, webhooks, deliveryRepo, sessionId } = makeSessionMessageDeps();
    await deliveryRepo.put({ message_id: 8, platform: "discord", external_id: "discord-existing", ts: 1 });
    handleEvent(deps, sessionMessage(sessionId, "update", { id: 8, author_type: "task", content: "completed" }));
    await flushEgress();

    expect(webhooks.editForSession).toHaveBeenCalledWith(sessionId, "discord-existing", "**Task**\ncompleted");
    expect(webhooks.send).not.toHaveBeenCalled();
  });

  it("posts thinking as a quote by default and drops it with message optimization", async () => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    handleEvent(deps, sessionMessage(sessionId, "create", { id: 9, author_type: "thinking", content: "private reasoning" }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({ content: "> private reasoning" }));

    const optimized = makeSessionMessageDeps({ messageOptimizationEnabled: true });
    handleEvent(optimized.deps, sessionMessage(optimized.sessionId, "create", { id: 10, author_type: "thinking", content: "hidden" }));
    await flushEgress();
    expect(optimized.webhooks.send).not.toHaveBeenCalled();
  });

  it("drops running and successful tool messages, posting only failures", async () => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 12,
      author_type: "tool",
      author_label: "Bash",
      content: "実行中",
    }));
    handleEvent(deps, sessionMessage(sessionId, "update", {
      id: 12,
      author_type: "tool",
      author_label: "Bash",
      content: "成功",
      metadata: { is_error: false },
    }));
    await flushEgress();
    expect(webhooks.send).not.toHaveBeenCalled();

    handleEvent(deps, sessionMessage(sessionId, "update", {
      id: 18,
      author_type: "tool",
      author_label: "Skill: cc-test",
      content: "失敗",
      metadata: { is_error: true },
    }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({
      content: "`Skill: cc-test`: 失敗",
    }));

    // An unmapped result is emitted as a create event and must still expose its
    // failure to the Discord relay.
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 19,
      author_type: "tool",
      author_label: "Tool",
      content: "失敗",
      metadata: { is_error: true },
    }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenLastCalledWith(expect.anything(), expect.objectContaining({
      content: "Tool: 失敗",
    }));
  });

  it("drops Cc-originated inject echoes ([自動確認] / [Cc policy update]) but keeps provenance injects", async () => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 21,
      author_type: "system",
      author_label: "User",
      author_platform: null,
      content: "[自動確認] Cc の作業状態に応じた確認です。\nworkflow=unknown; state=unknown",
      metadata: { inject_source: "auto:stall-nudge", inject_is_cc: true },
    }));
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 22,
      author_type: "system",
      author_label: "User",
      author_platform: null,
      content: "[Cc policy update]\nbranch: main\nworkPolicy: ...",
      metadata: { inject_source: "cc-session-work-policy", inject_is_cc: true },
    }));
    await flushEgress();
    expect(webhooks.send).not.toHaveBeenCalled();

    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 23,
      author_type: "system",
      author_label: "Reaction",
      author_platform: "discord-reaction",
      content: "絵文字から展開した依頼",
      metadata: { inject_source: "discord-reaction:wf", inject_is_cc: true, injection: { kind: "reaction" } },
    }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledTimes(1);
    expect(isCcInjectEcho({ author_type: "assistant", metadata: { inject_is_cc: true } })).toBe(false);
  });

  it("drops terminal and injected user messages while relaying web and Slack ingress", async () => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 13,
      author_type: "user",
      author_label: "User",
      author_platform: null,
      content: "/session-end",
    }));
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 14,
      author_type: "user",
      author_label: "User",
      author_platform: "lictor",
      content: "[自動確認] しばらく応答が止まっているようです。",
    }));
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 17,
      author_type: "user",
      author_label: "User",
      author_platform: "discord",
      content: "Discord から送った指示",
    }));
    await flushEgress();
    expect(webhooks.send).not.toHaveBeenCalled();

    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 15,
      author_type: "user",
      author_label: "User",
      author_platform: "web",
      content: "WebUI から送った指示",
    }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({
      content: "WebUI から送った指示",
    }));

    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 16,
      author_type: "user",
      author_label: "User",
      author_platform: "slack",
      content: "Slack から送った指示",
    }));
    await flushEgress();
    expect(webhooks.send).toHaveBeenLastCalledWith(expect.anything(), expect.objectContaining({
      content: "Slack から送った指示",
    }));
  });

  it("drops oversized attachment data before decoding it for Discord", async () => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    const oversizedData = {
      length: 32 * 1024 * 1024 + 1,
      valueOf: () => { throw new Error("oversized attachment was decoded"); },
    } as unknown as string;
    handleEvent(deps, sessionMessage(sessionId, "create", {
      id: 11,
      content: "",
      attachments: [{ kind: "image", media_type: "image/png", data: oversizedData }],
    }));
    await flushEgress();

    expect(webhooks.send).toHaveBeenCalledWith(expect.anything(), expect.objectContaining({ content: "(attachment)" }));
    expect(webhooks.send.mock.calls[0]?.[1]).not.toHaveProperty("files");
  });

  it("does not use transcript.frame as a Discord egress input", async () => {
    const { deps, webhooks, sessionId } = makeSessionMessageDeps();
    handleEvent(deps, { type: "transcript.frame", target_session_id: sessionId, seq: 1, kind: "text", payload: { role: "assistant", text: "legacy" }, ts: 1 });
    await flushEgress();
    expect(webhooks.send).not.toHaveBeenCalled();
  });
});

function sessionMessage(
  sessionId: string,
  op: "create" | "update",
  overrides: Partial<SessionMessagePayload>,
): Extract<import("../events.js").ConcordiaEvent, { type: "session.message" }> {
  return {
    type: "session.message",
    target_session_id: sessionId,
    op,
    ts: 100,
    message: {
      id: 1,
      session_id: sessionId,
      ts: 100,
      edited_ts: null,
      author_type: "assistant",
      author_label: "Assistant",
      author_platform: null,
      content: "message",
      embeds: null,
      components: null,
      attachments: null,
      reference_id: null,
      metadata: null,
      dedupe_key: "frame:1",
      ...overrides,
    },
  };
}

function makeSessionMessageDeps(opts: { messageOptimizationEnabled?: boolean } = {}): {
  deps: EgressDeps;
  webhooks: { getForSession: ReturnType<typeof vi.fn>; getForChannel: ReturnType<typeof vi.fn>; send: ReturnType<typeof vi.fn>; editForSession: ReturnType<typeof vi.fn> };
  deliveryRepo: ReturnType<typeof makeSessionMessageDeliveryRepo>;
  sessionId: string;
} {
  const db = makeTestDb();
  const sessionId = "s1";
  const sessionChannelsRepo = makeDiscordSessionChannelsRepo(testDbPort(db));
  sessionChannelsRepo.upsert({ session_id: sessionId, channel_id: "ch-session", status: "active" });
  const webhooks = {
    getForSession: vi.fn(async () => ({ id: "wh-session" })),
    getForChannel: vi.fn(),
    send: vi.fn(async () => ({ id: "discord-1" })),
    editForSession: vi.fn(async () => true),
  };
  const deps: EgressDeps = {
    guild: {} as Guild,
    layout: { metaChannels: {}, guildId: "guild" } as DiscordConfigSnapshot,
    webhooks: webhooks as unknown as WebhookPool,
    readModel: { getSessionRelayState: () => ({ sessionId, provider: "claude-code", status: "active", roleLabel: "Claude Code", model: null, currentTask: null, webhookName: null, webhookAvatarUrl: null, delegationEmoji: null }) } as never,
    sessionChannelsRepo,
    messageMap: makeDiscordMessageMapRepo(testDbPort(db)),
    deliveryRepo: makeSessionMessageDeliveryRepo(testDbPort(db)),
    messageOptimizationEnabled: opts.messageOptimizationEnabled,
    log: { warn: vi.fn() },
  };
  return { deps, webhooks, deliveryRepo: deps.deliveryRepo, sessionId };
}

/** 配送の記録は DB の口 (transaction の BEGIN は次の setImmediate) を通るので、 macrotask ごと回す。 */
async function flushEgress(): Promise<void> {
  for (let i = 0; i < 10; i += 1) await new Promise((resolve) => setImmediate(resolve));
}

// --- ターン終了の signal (アイドル通知の契機) --------------------------------
// isCompletionMessage は delegation の task カード専用で、セッション自身の最終応答では
// 発火しない。コンテキスト使用量の通知を completion に繋いだ最初の実装は、実測でほぼ
// 鳴らなかった (2026-09-07)。アイドル判定には別 signal を使う。
describe("isTurnEndMessage", () => {
  const message = (author_type: string, phase?: string): SessionMessagePayload =>
    ({ author_type, metadata: phase ? { phase } : null } as unknown as SessionMessagePayload);

  it("最終応答と会話要約でターン終了とみなす", () => {
    expect(isTurnEndMessage(message("assistant", "final_answer"))).toBe(true);
    expect(isTurnEndMessage(message("summary"))).toBe(true);
  });

  it("途中経過ではターン終了にしない", () => {
    // 含めるとターン中に何度も『終わった』ことになる。
    expect(isTurnEndMessage(message("assistant", "commentary"))).toBe(false);
    expect(isTurnEndMessage(message("assistant"))).toBe(false);
    expect(isTurnEndMessage(message("thinking"))).toBe(false);
    expect(isTurnEndMessage(message("tool"))).toBe(false);
    expect(isTurnEndMessage(message("user"))).toBe(false);
  });

  it("delegation の task カードはターン終了ではない", () => {
    // こちらは completion 側 (チャンネル名の状態タグ) が拾う。
    expect(isTurnEndMessage(message("task"))).toBe(false);
    expect(isTurnEndMessage(message("delegation"))).toBe(false);
  });
});
