import { ChannelType, type Message } from "discord.js";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { handleMessage, resolveMetaKind, resolveMetaReplyTarget, type IngressDeps } from "./ingress.js";
import { clearInjectAcks, takeInjectAck } from "./inject-ack.js";

describe("discord ingress inject acceptance reactions", () => {
  beforeEach(() => {
    clearInjectAcks();
  });

  afterEach(() => {
    clearInjectAcks();
    vi.unstubAllGlobals();
  });

  it("reacts immediately when a codex session accepts a Discord inject", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("codex-cli");
    const msg = makeMessage();

    await handleMessage(deps, msg);

    expect(fetchMock).toHaveBeenCalledTimes(2);
    expect(msg.react).toHaveBeenCalledWith("✅");
    expect(takeInjectAck("s1")).toBeNull();
  });

  it("keeps non-codex inject reactions deferred", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    const msg = makeMessage();

    await handleMessage(deps, msg);

    expect(fetchMock).toHaveBeenCalledTimes(1);
    expect(msg.react).not.toHaveBeenCalled();
    expect(takeInjectAck("s1")).toMatchObject({ channelId: "chan1", messageId: "msg1" });
  });

  it("falls back to deferred ack when the codex acceptance reaction fails", async () => {
    stubSuccessfulFetch();
    const deps = makeDeps("codex-cli");
    const react = vi.fn(async () => {
      throw new Error("missing permissions");
    });
    const msg = makeMessage({ react });

    await handleMessage(deps, msg);

    expect(react).toHaveBeenCalledWith("✅");
    expect(takeInjectAck("s1")).toMatchObject({ channelId: "chan1", messageId: "msg1" });
    expect(deps.log.warn).toHaveBeenCalledWith(expect.stringContaining("accepted react failed"));
  });
});

describe("discord ingress chat routing", () => {
  it("recognizes the configured boyaki meta channel", () => {
    const configRepo = {
      all: vi.fn(() => ({ boyaki_channel_id: "boyaki-1" })),
    } as unknown as IngressDeps["configRepo"];
    expect(resolveMetaKind(configRepo, "boyaki-1")).toBe("boyaki");
  });

  it("recognizes the configured Genius meta channel", () => {
    const configRepo = {
      all: vi.fn(() => ({ genius_channel_id: "genius-1" })),
    } as unknown as IngressDeps["configRepo"];
    expect(resolveMetaKind(configRepo, "genius-1")).toBe("genius");
  });

  it("rejects the control trigger in subsidiary guilds", async () => {
    const deps = { ...makeDeps("codex-cli"), subsidiary: true };
    const msg = makeMessage({ content: "control" });
    await handleMessage(deps, msg);
    expect((msg.channel as unknown as { send: ReturnType<typeof vi.fn> }).send).not.toHaveBeenCalled();
    expect(msg.reply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("利用できません") }));
  });

  it("keeps the control trigger available in the head-office guild", async () => {
    const msg = makeMessage({ content: "control" });
    await handleMessage(makeDeps("codex-cli"), msg);
    expect((msg.channel as unknown as { send: ReturnType<typeof vi.fn> }).send).toHaveBeenCalledOnce();
  });

  it("records a domain-review reply before control and intake routing can consume it", async () => {
    const handleDomainReviewReply = vi.fn(async () => ({ handled: true, reply: "recorded" }));
    const intakeProcess = vi.fn(async () => ({ replyText: "intake" }));
    const routeFederationIngress = vi.fn(() => true);
    const deps: IngressDeps = {
      ...makeDeps("claude-code"),
      handleDomainReviewReply,
      routeFederationIngress,
      intake: {
        intakeChannelId: "chan1",
        process: intakeProcess,
        isLocked: () => false,
      },
    };
    const msg = makeMessage({
      content: "control",
      reference: { messageId: "domain-review-post" },
    });

    await handleMessage(deps, msg);

    expect(handleDomainReviewReply).toHaveBeenCalledWith({
      messageId: "domain-review-post",
      authorId: "user1",
      text: "control",
      source: "discord:chan1/msg1",
    });
    expect(routeFederationIngress).not.toHaveBeenCalled();
    expect(intakeProcess).not.toHaveBeenCalled();
    expect((msg.channel as unknown as { send: ReturnType<typeof vi.fn> }).send).not.toHaveBeenCalled();
  });

  it("injects replies into the existing session", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    const msg = makeMessage({ reference: { messageId: "parent" } });
    await handleMessage(deps, msg);
    expect(fetchMock).toHaveBeenCalledOnce();
    expect(fetchMock.mock.calls[0][0]).toBe("http://concordia.test/v1/sessions/s1/inject");
    expect(deps.log.info).toHaveBeenCalledWith(expect.stringContaining("inject ok"));
  });

  it("signals a human return only after a successful session inject", async () => {
    stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.onHumanReturn = vi.fn();

    await handleMessage(deps, makeMessage());

    expect(deps.onHumanReturn).toHaveBeenCalledOnce();
    expect(deps.onHumanReturn).toHaveBeenCalledWith("s1", "chan1", "user1");
  });

  it("does not signal a human return when the session inject is rejected", async () => {
    vi.stubGlobal("fetch", vi.fn(async () => ({ ok: false, status: 503 })));
    const deps = makeDeps("claude-code");
    deps.onHumanReturn = vi.fn();

    await handleMessage(deps, makeMessage());

    expect(deps.onHumanReturn).not.toHaveBeenCalled();
  });

  it("starts a standalone emoji workflow in a session thread without a chat target", async () => {
    const deps = makeDeps("codex-cli");
    const handle = vi.fn(async () => undefined);
    deps.workflow = { handle };
    deps.isWorkflowUserAllowed = () => true;
    deps.sessionChannelsRepo.findByChannelId = vi.fn(() => ({
      session_id: "s1",
      channel_id: "chan1",
      channel_kind: "thread",
      status: "active",
    })) as never;
    const msg = makeMessage({
      content: "🙏",
      channel: { type: ChannelType.PublicThread, parentId: "forum1", send: vi.fn() },
    });

    await handleMessage(deps, msg);

    expect(handle).toHaveBeenCalledWith(
      expect.objectContaining({
        platform: "discord",
        sourceMessageId: "msg1",
        emoji: "🙏",
        sessionId: "s1",
        messageText: "",
      }),
      expect.any(Function),
      expect.any(Function),
    );
    // 単発の絵文字投稿は「対象へ付けたリアクション」ではない (PowerShell を実行させない)。
    expect((handle.mock.calls[0] as unknown as [Record<string, unknown>])[0]).not.toHaveProperty("reactionOnMessage");
  });

  it("shares the resolved content message rather than the standalone emoji", async () => {
    const deps = makeDeps("codex-cli");
    const handle = vi.fn(async () => undefined);
    deps.workflow = { handle };
    deps.isWorkflowUserAllowed = () => true;
    deps.sessionChannelsRepo.findByChannelId = vi.fn(() => ({ session_id: "s1", channel_id: "chan1", channel_kind: "thread", status: "active" })) as never;
    deps.chatRepo = { latestForSession: () => ({ id: 12, text: "保存する本文", author_label: "author" }) } as never;
    deps.messageMap = { findDiscordId: (id: number) => id === 12 ? "content-message" : null } as never;
    await handleMessage(deps, makeMessage({ content: "👀", channel: { type: ChannelType.PublicThread, parentId: "forum1", send: vi.fn() } }));
    expect(handle).toHaveBeenCalledWith(expect.objectContaining({ sourceMessageId: "msg1",
      shareSource: { channelId: "chan1", messageId: "content-message" } }), expect.any(Function), expect.any(Function));
  });

  it("does not start a standalone emoji workflow in a legacy session channel", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("codex-cli");
    const handle = vi.fn(async () => undefined);
    deps.workflow = { handle };
    deps.isWorkflowUserAllowed = () => true;

    await handleMessage(deps, makeMessage({ content: "🙏" }));

    expect(handle).not.toHaveBeenCalled();
    expect(fetchMock).toHaveBeenCalledTimes(2);
  });

  it("stores image attachments and adds their local paths to the inject", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.storeImages = vi.fn(async () => ["C:\\Temp\\discord-image.png"]);
    const attachments = new Map([["image-1", {
      contentType: "image/png",
      name: "capture.png",
      size: 123,
      url: "https://cdn.discordapp.com/attachments/1/2/capture.png",
    }]]);

    await handleMessage(deps, makeMessage({ content: "この画面を確認して", attachments }));

    expect(deps.storeImages).toHaveBeenCalledWith(expect.objectContaining({
      messageId: "msg1",
      sessionId: "s1",
    }));
    const body = JSON.parse(String((fetchMock.mock.calls[0][1] as RequestInit).body)) as { text: string };
    expect(body.text).toContain("この画面を確認して");
    expect(body.text).toContain("C:\\Temp\\discord-image.png");
  });

  it("injects an image-only Discord message instead of dropping empty content", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.storeImages = vi.fn(async () => ["C:\\Temp\\discord-image.png"]);
    const attachments = new Map([["image-1", {
      contentType: "image/png",
      name: "capture.png",
      size: 123,
      url: "https://cdn.discordapp.com/attachments/1/2/capture.png",
    }]]);

    await handleMessage(deps, makeMessage({ content: "", attachments }));

    expect(fetchMock).toHaveBeenCalledOnce();
    const body = JSON.parse(String((fetchMock.mock.calls[0][1] as RequestInit).body)) as { text: string };
    expect(body.text).toContain("添付画像の内容を読み取って対応してください");
  });

  it("injects a file-only Discord message (PDF etc.) instead of dropping it as empty content", async () => {
    // 2026-10-23: 相談部屋で画像以外の添付だけの投稿が「skip empty content」で捨てられていた。
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.storeFiles = vi.fn(async () => [{
      path: "C:/Temp/s1-msg1-1-plan.pdf", name: "plan.pdf", size: 2048, text: null, textTruncated: false,
    }]);
    const attachments = new Map([["file-1", {
      contentType: "application/pdf",
      name: "plan.pdf",
      size: 2048,
      url: "https://cdn.discordapp.com/attachments/1/2/plan.pdf",
    }]]);

    await handleMessage(deps, makeMessage({ content: "", attachments }));

    expect(deps.storeFiles).toHaveBeenCalledWith(expect.objectContaining({ messageId: "msg1", sessionId: "s1" }));
    expect(fetchMock).toHaveBeenCalledOnce();
    const body = JSON.parse(String((fetchMock.mock.calls[0][1] as RequestInit).body)) as { text: string };
    expect(body.text).toContain("添付ファイルの内容を読み取って対応してください");
    expect(body.text).toContain("C:/Temp/s1-msg1-1-plan.pdf");
  });

  it("相談部屋のセッションは画像も画像以外も相談者の添付の置き場所へ保存する", async () => {
    stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.consultAttachmentDir = vi.fn(() => "C:/Temp/concordia-consult-attachments/123456789");
    deps.storeImages = vi.fn(async () => ["C:/Temp/concordia-consult-attachments/123456789/a.png"]);
    deps.storeFiles = vi.fn(async () => []);
    const attachments = new Map<string, unknown>([
      ["image-1", { contentType: "image/png", name: "a.png", size: 10, url: "https://cdn.discordapp.com/attachments/1/2/a.png" }],
      ["file-1", { contentType: "text/plain", name: "b.txt", size: 10, url: "https://cdn.discordapp.com/attachments/1/2/b.txt" }],
    ]);

    await handleMessage(deps, makeMessage({ content: "見てください", attachments }));

    expect(deps.consultAttachmentDir).toHaveBeenCalledWith("s1");
    const inboxRoot = "C:/Temp/concordia-consult-attachments/123456789";
    expect(deps.storeImages).toHaveBeenCalledWith(expect.objectContaining({ inboxRoot }));
    expect(deps.storeFiles).toHaveBeenCalledWith(expect.objectContaining({
      inboxRoot, attachments: [expect.objectContaining({ name: "b.txt" })],
    }));
  });

  it("rejects an unsupported image instead of silently injecting the accompanying text", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.storeImages = vi.fn(async () => {
      throw new Error("EACCES: C:\\private\\image.svg");
    });
    const attachments = new Map([["image-1", {
      contentType: "image/svg+xml",
      name: "capture.svg",
      size: 123,
      url: "https://cdn.discordapp.com/attachments/1/2/capture.svg",
    }]]);
    const msg = makeMessage({ content: "この画像を確認して", attachments });

    await handleMessage(deps, msg);

    expect(deps.storeImages).toHaveBeenCalledOnce();
    expect(fetchMock).not.toHaveBeenCalled();
    expect(msg.reply).toHaveBeenCalledWith(expect.objectContaining({
      content: "画像をセッションへ渡せませんでした: 画像の取得または保存中に内部エラーが発生しました",
    }));
    expect(deps.log.warn).not.toHaveBeenCalledWith(expect.stringContaining("C:\\private"));
  });

  it("injects Discord embed text and proxied images even when message content is empty", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.storeImages = vi.fn(async () => ["C:\\Temp\\discord-embed.png"]);
    const embeds = [{
      author: { name: "Status bot" },
      provider: null,
      title: "Build result",
      description: "Open the preview and diagnose the failure.",
      url: "https://example.com/report",
      fields: [{ name: "status", value: "failed", inline: true }],
      image: {
        url: "https://example.com/image.png",
        proxyURL: "https://media.discordapp.net/external/token/image.png",
      },
      thumbnail: null,
    }];

    await handleMessage(deps, makeMessage({ content: "", embeds }));

    expect(deps.storeImages).toHaveBeenCalledWith(expect.objectContaining({
      attachments: [expect.objectContaining({
        size: null,
        url: "https://media.discordapp.net/external/token/image.png",
      })],
      messageId: "msg1",
      sessionId: "s1",
    }));
    const body = JSON.parse(String((fetchMock.mock.calls[0][1] as RequestInit).body)) as { text: string };
    expect(body.text).toContain("Discord embed の内容を確認して対応してください");
    expect(body.text).toContain("title: Build result");
    expect(body.text).toContain("field status: failed");
    expect(body.text).toContain("C:\\Temp\\discord-embed.png");
  });

  it("injects a text-only embed instead of treating it as an empty message", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    const embeds = [{
      author: null,
      provider: { name: "Build service" },
      title: "Deployment complete",
      description: "Version 42 is live.",
      url: "https://example.com/releases/42",
      fields: [],
      footer: { text: "production" },
      timestamp: "2026-08-23T01:00:00.000Z",
      image: null,
      thumbnail: null,
      video: null,
    }];

    await handleMessage(deps, makeMessage({ content: "", embeds }));

    expect(fetchMock).toHaveBeenCalledOnce();
    const body = JSON.parse(String((fetchMock.mock.calls[0][1] as RequestInit).body)) as { text: string };
    expect(body.text).toContain("title: Deployment complete");
    expect(body.text).toContain("footer: production");
  });

  it("marks an authorized spoken session-end request after a successful inject", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.isSessionEndUserAllowed = () => true;

    await handleMessage(deps, makeMessage({ content: "セッションを終了してください" }));

    expect(fetchMock).toHaveBeenCalledOnce();
    expect(deps.sessionsRepo.mergeMetadata).toHaveBeenCalledWith(
      "s1",
      expect.objectContaining({ session_end_requested_at: expect.any(Number) }),
    );
  });

  it("fails closed for a spoken session-end request when authorization is not wired", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    const msg = makeMessage({ content: "session-end してください" });

    await handleMessage(deps, msg);

    expect(fetchMock).not.toHaveBeenCalled();
    expect(deps.sessionsRepo.mergeMetadata).not.toHaveBeenCalled();
    expect(msg.reply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("終了権限") }));
  });

  // 2026-10-03 neco 指示: 相談窓口で「終了」と言われたら相談のセッションを終える (tech-consultation.md §6.1)。
  it("marks a one-word 終了 as a session-end request in a consult session, including from the requester", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.isConsultSession = () => true;
    (deps.sessionsRepo.findSession as ReturnType<typeof vi.fn>).mockReturnValue({
      id: "s1", provider: "claude-code", status: "active", repo_path: "/consult/engineer",
      metadata: JSON.stringify({ discord_requester_user_id: "user1" }),
    });

    await handleMessage(deps, makeMessage({ content: "終了です。" }));

    expect(fetchMock).toHaveBeenCalledOnce();
    expect(deps.sessionsRepo.mergeMetadata).toHaveBeenCalledWith(
      "s1",
      expect.objectContaining({ session_end_requested_at: expect.any(Number) }),
    );
  });

  it("does not treat a one-word 終了 as a session-end request outside consult sessions", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.isSessionEndUserAllowed = () => true;
    deps.isConsultSession = () => false;

    await handleMessage(deps, makeMessage({ content: "終了" }));

    expect(fetchMock).toHaveBeenCalledOnce();
    expect(deps.sessionsRepo.mergeMetadata).not.toHaveBeenCalled();
  });

  it("rejects a consult 終了 from someone who is neither the requester nor authorized", async () => {
    const fetchMock = stubSuccessfulFetch();
    const deps = makeDeps("claude-code");
    deps.isConsultSession = () => true;
    (deps.sessionsRepo.findSession as ReturnType<typeof vi.fn>).mockReturnValue({
      id: "s1", provider: "claude-code", status: "active", repo_path: "/consult/engineer",
      metadata: JSON.stringify({ discord_requester_user_id: "someone-else" }),
    });
    const msg = makeMessage({ content: "おわり" });

    await handleMessage(deps, msg);

    expect(fetchMock).not.toHaveBeenCalled();
    expect(deps.sessionsRepo.mergeMetadata).not.toHaveBeenCalled();
    expect(msg.reply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("終了権限") }));
  });

  it("treats [OK] as an ordinary message now that the vibes acceptance lane is retired", async () => {
    const fetchMock = stubSuccessfulFetch();
    const msg = makeMessage({ content: "[OK]" });

    await handleMessage(makeDeps("codex-cli"), msg);

    expect(fetchMock).toHaveBeenCalled();
    expect(msg.reply).not.toHaveBeenCalledWith(expect.objectContaining({
      content: expect.stringContaining("受け入れ権限"),
    }));
  });
});

function stubSuccessfulFetch() {
  const fetchMock = vi.fn(async (..._args: unknown[]) => ({ ok: true, status: 200 }));
  vi.stubGlobal("fetch", fetchMock);
  return fetchMock;
}

// 2026-09-01 neco 指示 3: Session forum の聞き返しへの返信は、 inject にもチャットにも
// 載せず、 その場で spawn を再開する回答として取り込む。
describe("Session forum の不足情報への返信", () => {
  afterEach(() => vi.unstubAllGlobals());

  function makeThreadDeps(handled: boolean) {
    const handleForumSpawnIntakeReply = vi.fn(async () => handled);
    const deps: IngressDeps = {
      ...makeDeps("claude-code"),
      // Session forum のスレッドはまだセッションを持たない。
      sessionChannelsRepo: {
        findByChannelId: vi.fn(() => null),
      } as unknown as IngressDeps["sessionChannelsRepo"],
      handleForumSpawnIntakeReply,
    };
    return { deps, handleForumSpawnIntakeReply };
  }

  const threadMessage = () => makeMessage({
    channelId: "thread-1",
    id: "reply-1",
    content: "Concordia の受付文言を直して",
    channel: { type: ChannelType.PublicThread, parentId: "forum-1", send: vi.fn() },
  });

  it("回答として取り込まれたら通常経路へ流さない", async () => {
    const fetchMock = vi.fn();
    vi.stubGlobal("fetch", fetchMock);
    const { deps, handleForumSpawnIntakeReply } = makeThreadDeps(true);

    await handleMessage(deps, threadMessage());

    expect(handleForumSpawnIntakeReply).toHaveBeenCalledWith(expect.objectContaining({
      guildId: "guild1",
      channelId: "thread-1",
      messageId: "reply-1",
      authorId: "user1",
    }));
    expect(fetchMock).not.toHaveBeenCalled();
  });

  it("対象外なら従来どおり素通しする", async () => {
    const fetchMock = vi.fn();
    vi.stubGlobal("fetch", fetchMock);
    const { deps, handleForumSpawnIntakeReply } = makeThreadDeps(false);

    await handleMessage(deps, threadMessage());

    expect(handleForumSpawnIntakeReply).toHaveBeenCalledOnce();
    // ルーティング先の無いチャンネルなので何も起きない (例外にしない)。
    expect(fetchMock).not.toHaveBeenCalled();
    expect(deps.log.info).toHaveBeenCalledWith(expect.stringContaining("no routing target"));
  });

  it("回答の取り込みが失敗しても投稿を落とさない", async () => {
    vi.stubGlobal("fetch", vi.fn());
    const { deps } = makeThreadDeps(false);
    deps.handleForumSpawnIntakeReply = vi.fn(async () => { throw new Error("thread gone"); });

    await handleMessage(deps, threadMessage());

    expect(deps.log.warn).toHaveBeenCalledWith(expect.stringContaining("intake reply failed"));
  });
});

function makeDeps(provider: string): IngressDeps {
  return {
    configRepo: { all: vi.fn(() => ({})) } as unknown as IngressDeps["configRepo"],
    sessionChannelsRepo: {
      findByChannelId: vi.fn(() => ({ session_id: "s1", channel_id: "chan1", status: "active" })),
    } as unknown as IngressDeps["sessionChannelsRepo"],
    sessionsRepo: {
      findSession: vi.fn(() => ({ id: "s1", provider, status: "active", repo_path: "/repo" })),
      listSessions: vi.fn(() => []),
      mergeMetadata: vi.fn(),
    } as unknown as IngressDeps["sessionsRepo"],
    concordiaUrl: "http://concordia.test",
    log: { info: vi.fn(), warn: vi.fn() },
  };
}

function makeMessage(overrides: Record<string, unknown> = {}): Message {
  return {
    author: { bot: false, id: "user1", username: "User" },
    guildId: "guild1",
    channelId: "chan1",
    id: "msg1",
    channel: { type: ChannelType.GuildText, send: vi.fn() },
    content: "hello",
    attachments: new Map(),
    embeds: [],
    member: { nickname: "Kazumi" },
    react: vi.fn(async () => undefined),
    reply: vi.fn(async () => undefined),
    ...overrides,
  } as unknown as Message;
}

// Astra With Sidecar: Session forum スレッドの人間入力は、論理会話の担当 (交代後の後継を含む) へ
// 渡し、交代中は保存だけして inject しない (spec/feature/astra-with-sidecar.md)。
describe("論理会話 (Astra With Sidecar) の受付", () => {
  afterEach(() => vi.unstubAllGlobals());

  function makeConversationDeps(decision: Awaited<ReturnType<NonNullable<IngressDeps["conversationIngress"]>["accept"]>>) {
    const accept = vi.fn(async () => decision);
    const reportDelivery = vi.fn(async () => undefined);
    const deps: IngressDeps = {
      ...makeDeps("claude-code"),
      sessionChannelsRepo: {
        findByChannelId: vi.fn(() => ({ session_id: "s1", channel_id: "thread-1", status: "active", channel_kind: "thread" })),
      } as unknown as IngressDeps["sessionChannelsRepo"],
      isSessionEndUserAllowed: () => true,
      conversationIngress: { accept, reportDelivery },
    };
    return { deps, accept, reportDelivery };
  }

  const threadMessage = (content = "設定画面を直して") => makeMessage({
    channelId: "thread-1",
    id: "msg-9",
    content,
    channel: { type: ChannelType.PublicThread, parentId: "forum-1", send: vi.fn() },
  });

  it("injects into the conversation owner and reports the delivery", async () => {
    const fetchMock = stubSuccessfulFetch();
    const { deps, accept, reportDelivery } = makeConversationDeps({ action: "inject", sessionId: "s2", inputId: 7 });

    await handleMessage(deps, threadMessage());

    expect(accept).toHaveBeenCalledWith(expect.objectContaining({
      guildId: "guild1", threadId: "thread-1", messageId: "msg-9", boundSessionId: "s1", canControlSession: true,
    }));
    expect(String(fetchMock.mock.calls[0]?.[0])).toContain("/v1/sessions/s2/inject");
    expect(reportDelivery).toHaveBeenCalledWith(7, "delivered", null);
  });

  it("only replies while the conversation is handing off", async () => {
    const fetchMock = stubSuccessfulFetch();
    const { deps, reportDelivery } = makeConversationDeps({ action: "held", reply: "交代中です" });
    const msg = threadMessage();

    await handleMessage(deps, msg);

    expect(fetchMock).not.toHaveBeenCalled();
    expect(reportDelivery).not.toHaveBeenCalled();
    expect(msg.reply).toHaveBeenCalledWith(expect.objectContaining({ content: "交代中です" }));
  });

  it("drops a duplicate message silently", async () => {
    const fetchMock = stubSuccessfulFetch();
    const { deps } = makeConversationDeps({ action: "duplicate" });
    const msg = threadMessage();
    await handleMessage(deps, msg);
    expect(fetchMock).not.toHaveBeenCalled();
    expect(msg.reply).not.toHaveBeenCalled();
  });

  it("reports a failed delivery when the inject is refused", async () => {
    vi.stubGlobal("fetch", vi.fn(async () => ({ ok: false, status: 409, text: async () => "" })));
    const { deps, reportDelivery } = makeConversationDeps({ action: "inject", sessionId: "s1", inputId: 8 });
    await handleMessage(deps, threadMessage());
    expect(reportDelivery).toHaveBeenCalledWith(8, "failed", "inject http 409");
  });

  it("keeps the ordinary path for threads without a conversation", async () => {
    const fetchMock = stubSuccessfulFetch();
    const { deps, reportDelivery } = makeConversationDeps({ action: "passthrough" });
    await handleMessage(deps, threadMessage());
    expect(String(fetchMock.mock.calls[0]?.[0])).toContain("/v1/sessions/s1/inject");
    expect(reportDelivery).not.toHaveBeenCalled();
  });
});

describe("meta channel reply reference (spec/feature/patrol-chat.md §7)", () => {
  it("resolves a Discord reply to the known chat message, or null", () => {
    const messageMap = { findChatId: vi.fn((id: string) => (id === "d-root" ? 42 : null)) } as unknown as IngressDeps["messageMap"];
    expect(resolveMetaReplyTarget({ messageMap }, { reference: { messageId: "d-root" } } as unknown as Message)).toBe(42);
    expect(resolveMetaReplyTarget({ messageMap }, { reference: { messageId: "d-other" } } as unknown as Message)).toBeNull();
    expect(resolveMetaReplyTarget({ messageMap }, { reference: null } as unknown as Message)).toBeNull();
    expect(resolveMetaReplyTarget({ messageMap: undefined }, { reference: { messageId: "d-root" } } as unknown as Message)).toBeNull();
  });
});
