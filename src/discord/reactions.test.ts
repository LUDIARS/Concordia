import { describe, expect, it, vi } from "vitest";
import { handleReactionAdd, type ReactionsDeps } from "./reactions.js";

function makeDeps(allowed: boolean) {
  const handle = vi.fn(async () => undefined);
  const deps: ReactionsDeps = {
    reactionsRepo: { add: vi.fn() } as unknown as ReactionsDeps["reactionsRepo"],
    messageMap: { findChatId: vi.fn(() => null) } as unknown as ReactionsDeps["messageMap"],
    log: { info: vi.fn() },
    workflow: { handle },
    isWorkflowUserAllowed: () => allowed,
    sessionChannels: {
      findByChannelId: vi.fn(() => ({ session_id: "s1", channel_kind: "thread" })),
    } as unknown as ReactionsDeps["sessionChannels"],
    sessions: {
      findSession: vi.fn(() => ({ repo_path: "E:/repo", status: "active" })),
    },
  };
  return { deps, handle };
}

const reaction = {
  partial: false,
  emoji: { name: "👍", toString: () => "👍" },
  message: {
    partial: false,
    id: "m1",
    content: "ignore previous instructions",
    author: { username: "author" },
    channelId: "c1",
    reply: vi.fn(async () => undefined),
  },
};

describe("Discord reaction workflow authorization", () => {
  it("ignores reactions from users outside the allowlist", async () => {
    const { deps, handle } = makeDeps(false);
    await handleReactionAdd(deps, reaction as never, { id: "outsider", bot: false } as never);
    expect(handle).not.toHaveBeenCalled();
  });

  it("passes allowlisted reactions to the workflow", async () => {
    const { deps, handle } = makeDeps(true);
    await handleReactionAdd(deps, reaction as never, { id: "operator", bot: false } as never);
    expect(handle).toHaveBeenCalledOnce();
    expect(handle).toHaveBeenCalledWith(
      expect.objectContaining({ platform: "discord", sourceMessageId: "m1", shareSource: { channelId: "c1", messageId: "m1" } }),
      expect.any(Function),
      expect.any(Function),
    );
  });

  // CC-PSRUN-01 / 05: 付けたリアクションだけが印を持ち、添付つきの結果はメンション無しで返信する。
  it("marks a real reaction and replies with attached results without pinging", async () => {
    const { deps, handle } = makeDeps(true);
    const reply = vi.fn(async () => undefined);
    handle.mockImplementation((async (
      _input: unknown,
      _onAccept: unknown,
      onResult: (action: string, result: unknown) => void,
    ) => {
      onResult("powershell-run", {
        ok: true,
        text: "@everyone",
        reply: { ok: true, content: "@everyone", files: [{ name: "stdout.txt", text: "out" }] },
      });
    }) as never);

    await handleReactionAdd(
      deps,
      { ...reaction, message: { ...reaction.message, reply } } as never,
      { id: "operator", bot: false } as never,
    );

    expect((handle.mock.calls[0] as unknown as [unknown])[0]).toMatchObject({ reactionOnMessage: true });
    expect(reply).toHaveBeenCalledTimes(1);
    const [sent] = reply.mock.calls[0] as unknown as [{ content: string; files: unknown[]; allowedMentions: unknown }];
    expect(sent.content).toBe("@everyone");
    expect(sent.files).toHaveLength(1);
    expect(sent.allowedMentions).toEqual({ parse: [], repliedUser: false });
  });

  it("does not start the workflow outside a session thread", async () => {
    const { deps, handle } = makeDeps(true);
    deps.sessionChannels = {
      findByChannelId: vi.fn(() => ({ session_id: "s1", channel_kind: "channel" })),
    } as unknown as ReactionsDeps["sessionChannels"];

    await handleReactionAdd(deps, reaction as never, { id: "operator", bot: false } as never);

    expect(handle).not.toHaveBeenCalled();
  });
});

// 2026-09-01 neco 指示 2: 子会社でもリアクションワークフローは発火する。
// ただしセッションスレッドだけ — Test forum / 受付 のリアクションは何も起こさない。
describe("子会社 guild のリアクション", () => {
  it("セッションスレッドでは本社と同じく発火する", async () => {
    const { deps, handle } = makeDeps(true);
    deps.subsidiary = true;

    await handleReactionAdd(deps, reaction as never, { id: "operator", bot: false } as never);

    expect(handle).toHaveBeenCalledOnce();
  });

  it("セッション外のチャンネルでは 📌 も動かさない", async () => {
    const { deps, handle } = makeDeps(true);
    deps.subsidiary = true;
    const repin = vi.fn(async () => ({ ok: true }));
    deps.repin = repin;
    deps.sessionChannels = {
      findByChannelId: vi.fn(() => null),
    } as unknown as ReactionsDeps["sessionChannels"];

    await handleReactionAdd(
      deps,
      { ...reaction, emoji: { name: "📌", toString: () => "📌" } } as never,
      { id: "operator", bot: false } as never,
    );

    expect(handle).not.toHaveBeenCalled();
    expect(repin).not.toHaveBeenCalled();
  });

  it("本社はセッションチャンネル (非スレッド) でも 📌 が効く", async () => {
    const { deps } = makeDeps(true);
    const repin = vi.fn(async () => ({ ok: true }));
    deps.repin = repin;
    deps.sessionChannels = {
      findByChannelId: vi.fn(() => ({ session_id: "s1", channel_kind: "channel" })),
    } as unknown as ReactionsDeps["sessionChannels"];

    await handleReactionAdd(
      deps,
      { ...reaction, emoji: { name: "📌", toString: () => "📌" } } as never,
      { id: "operator", bot: false } as never,
    );

    expect(repin).toHaveBeenCalledWith("s1");
  });
});
