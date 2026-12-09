/**
 * 配達が止まる全箇所が、 理由の分類を記録することの回帰テスト (spec/feature/discord-relay-health.md CC-RLYH-01)。
 *
 * 2026-12-02 の事故は、 配達の入口が何も返さずに終わる分岐だった。 分岐を足したときに
 * 記録を忘れると、 止まった理由がまた見えなくなる。
 *
 * @implements CC-RLYH-01
 */

import type { Guild } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import { makeDiscordMessageMapRepo, makeDiscordSessionChannelsRepo, type DiscordSessionStatus } from "../db/discord-repo.js";
import { makeSessionMessageDeliveryRepo } from "../db/session-message-delivery-repo.js";
import type { SessionMessagePayload } from "../shared/session-message-types.js";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import type { DiscordConfigSnapshot } from "./config.js";
import { handleEvent, type EgressDeps } from "./egress.js";
import type { RelayDropEvent } from "./relay-health/drop-reasons.js";
import type { WebhookPool } from "./webhook-pool.js";

const SESSION_ID = "s1";

function message(over: Partial<SessionMessagePayload> = {}): SessionMessagePayload {
  return {
    id: 7, session_id: SESSION_ID, ts: 100, edited_ts: null, author_type: "assistant", author_label: "Assistant",
    author_platform: null, content: "done", embeds: null, components: null, attachments: null, reference_id: null,
    metadata: { phase: "final_answer" }, dedupe_key: null, ...over,
  };
}

function setup(over: { sessionStatus?: string; chatRow?: unknown; channelStatus?: DiscordSessionStatus } = {}) {
  const db = makeTestDb();
  const sessionChannelsRepo = makeDiscordSessionChannelsRepo(testDbPort(db));
  sessionChannelsRepo.upsert({ session_id: SESSION_ID, channel_id: "ch-session", status: over.channelStatus ?? "active" });
  const webhooks = {
    getForSession: vi.fn(async () => ({ id: "wh" }) as unknown),
    getForChannel: vi.fn(async () => ({ id: "wh-meta" }) as unknown),
    send: vi.fn(async () => ({ id: "discord-1" }) as unknown),
    editForSession: vi.fn(async () => true),
  };
  const drops: RelayDropEvent[] = [];
  const deliveryRepo = makeSessionMessageDeliveryRepo(testDbPort(db));
  const deps: EgressDeps = {
    guild: {} as Guild,
    layout: { metaChannels: {}, guildId: "guild" } as DiscordConfigSnapshot,
    webhooks: webhooks as unknown as WebhookPool,
    readModel: {
      getSessionRelayState: () => ({
        sessionId: SESSION_ID, provider: "claude-code", status: over.sessionStatus ?? "active", roleLabel: "Claude Code",
        model: null, currentTask: null, webhookName: null, webhookAvatarUrl: null, delegationEmoji: null,
      }),
      getChatMessage: () => over.chatRow ?? null,
    } as never,
    sessionChannelsRepo,
    messageMap: makeDiscordMessageMapRepo(testDbPort(db)),
    deliveryRepo,
    drops: (event) => drops.push(event),
    log: { warn: vi.fn() },
  };
  return { deps, webhooks, drops, deliveryRepo };
}

async function flush(): Promise<void> {
  for (let i = 0; i < 20; i += 1) await new Promise((resolve) => setImmediate(resolve));
}

function sessionMessageEvent(msg: SessionMessagePayload, op: "create" | "update" = "create") {
  return { type: "session.message", target_session_id: SESSION_ID, op, message: msg, ts: 100 } as const;
}

function chatEvent(messageId = 42, channel = "system") {
  return {
    type: "chat.posted", message_id: messageId, channel, author_label: "x", session_id: SESSION_ID, ts: 100,
    is_actionable: false, scope: "world",
  } as never;
}

const chatRow = (over: Record<string, unknown> = {}) => ({
  id: 42, channel: "system", sessionId: SESSION_ID, authorLabel: "x", text: "hello", metadata: {}, ...over,
});

describe("session.message drop reasons", () => {
  it("delivers a final answer and records no drop", async () => {
    const { deps, drops, deliveryRepo } = setup();
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops).toEqual([]);
    expect(await deliveryRepo.findExternalId(7, "discord")).toBe("discord-1");
  });

  it("records inactive_session when the session is no longer active", async () => {
    const { deps, drops, webhooks } = setup({ sessionStatus: "lost" });
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops).toEqual([{ sessionId: SESSION_ID, reason: "inactive_session", path: "session.message", messageId: 7 }]);
    expect(webhooks.send).not.toHaveBeenCalled();
  });

  it("records inactive_session when the Discord surface is not active", async () => {
    const { deps, drops } = setup({ channelStatus: "ended" });
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["inactive_session"]);
  });

  it("records not_relayable for a successful tool call", async () => {
    const { deps, drops } = setup();
    handleEvent(deps, sessionMessageEvent(message({ author_type: "tool", metadata: {} })));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["not_relayable"]);
  });

  it("records output_policy when the department keeps final answers only and this is commentary", async () => {
    const { deps, drops } = setup();
    deps.relayOutputPolicy = () => ({ intermediate: false, injectTranscript: true });
    handleEvent(deps, sessionMessageEvent(message({ metadata: { phase: "commentary" } })));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["output_policy"]);
  });

  it("records already_delivered for a repeated create", async () => {
    const { deps, drops, deliveryRepo, webhooks } = setup();
    await deliveryRepo.put({ message_id: 7, platform: "discord", external_id: "old", ts: 1 });
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["already_delivered"]);
    expect(webhooks.send).not.toHaveBeenCalled();
  });

  it("records edit_failed when updating a delivered message fails", async () => {
    const { deps, drops, deliveryRepo, webhooks } = setup();
    await deliveryRepo.put({ message_id: 7, platform: "discord", external_id: "old", ts: 1 });
    webhooks.editForSession.mockResolvedValue(false);
    handleEvent(deps, sessionMessageEvent(message(), "update"));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["edit_failed"]);
  });

  it("records no_webhook when no webhook client can be prepared", async () => {
    const { deps, drops, webhooks } = setup();
    webhooks.getForSession.mockResolvedValue(null);
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["no_webhook"]);
  });

  it("records send_failed when the webhook send returns nothing, and stores no delivery", async () => {
    const { deps, drops, webhooks, deliveryRepo } = setup();
    webhooks.send.mockResolvedValue(null);
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["send_failed"]);
    expect(await deliveryRepo.findExternalId(7, "discord")).toBeNull();
  });

  it("adds the send failure summary (status and error code only) to send_failed", async () => {
    const { deps, drops, webhooks } = setup();
    webhooks.send.mockResolvedValue(null);
    (webhooks as unknown as { lastSendFailureDetail: () => string }).lastSendFailureDetail = () => "http=400 code=50035";
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops).toEqual([{ sessionId: SESSION_ID, reason: "send_failed", path: "session.message", messageId: 7, detail: "http=400 code=50035" }]);
  });

  it("records dispatch_error when the handler throws", async () => {
    const { deps, drops } = setup();
    deps.readModel = { getSessionRelayState: () => { throw new Error("boom"); } } as never;
    handleEvent(deps, sessionMessageEvent(message()));
    await flush();
    expect(drops).toEqual([{ sessionId: SESSION_ID, reason: "dispatch_error", path: "session.message", messageId: 7 }]);
  });

  it("never carries message text in the recorded event", async () => {
    const { deps, drops } = setup({ sessionStatus: "lost" });
    handleEvent(deps, sessionMessageEvent(message({ content: "SECRET-BODY" })));
    await flush();
    expect(JSON.stringify(drops)).not.toContain("SECRET-BODY");
  });
});

describe("chat.posted drop reasons", () => {
  it("records chat_row_missing when the chat row cannot be read", async () => {
    const { deps, drops } = setup({ chatRow: null });
    handleEvent(deps, chatEvent());
    await flush();
    expect(drops).toEqual([{ sessionId: SESSION_ID, reason: "chat_row_missing", path: "chat.posted", messageId: 42 }]);
  });

  it("records chat_from_discord for an echo of a Discord message", async () => {
    const { deps, drops } = setup({ chatRow: chatRow({ metadata: { source: "discord" } }) });
    handleEvent(deps, chatEvent());
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["chat_from_discord"]);
  });

  it("records chat_policy when a final-only department blocks an ordinary post", async () => {
    const { deps, drops } = setup({ chatRow: chatRow() });
    deps.relayOutputPolicy = () => ({ intermediate: false, injectTranscript: true });
    handleEvent(deps, chatEvent());
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["chat_policy"]);
  });

  it("records inactive_session when the session is not a relay target", async () => {
    const { deps, drops } = setup({ chatRow: chatRow(), sessionStatus: "lost" });
    handleEvent(deps, chatEvent());
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["inactive_session"]);
  });

  it("records channel_unresolved when a meta post has no configured channel", async () => {
    const { deps, drops } = setup({ chatRow: chatRow({ channel: "genius", sessionId: null }) });
    handleEvent(deps, chatEvent(42, "genius"));
    await flush();
    expect(drops.map((d) => d.reason)).toEqual(["channel_unresolved"]);
  });

  it("records no_webhook and send_failed on the session surface", async () => {
    const first = setup({ chatRow: chatRow() });
    first.webhooks.getForSession.mockResolvedValue(null);
    handleEvent(first.deps, chatEvent());
    await flush();
    expect(first.drops.map((d) => d.reason)).toEqual(["no_webhook"]);

    const second = setup({ chatRow: chatRow() });
    second.webhooks.send.mockResolvedValue(null);
    handleEvent(second.deps, chatEvent());
    await flush();
    expect(second.drops.map((d) => d.reason)).toEqual(["send_failed"]);
  });

  it("records no drop when the post is delivered", async () => {
    const { deps, drops, webhooks } = setup({ chatRow: chatRow() });
    handleEvent(deps, chatEvent());
    await flush();
    expect(drops).toEqual([]);
    expect(webhooks.send).toHaveBeenCalledTimes(1);
  });
});
