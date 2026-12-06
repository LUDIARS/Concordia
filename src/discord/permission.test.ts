import { afterEach, describe, expect, it, vi } from "vitest";
import { dispatchPermissionInteraction, summarizeToolInput } from "./permission.js";

describe("summarizeToolInput", () => {
  it("Bash/PowerShell はコマンド本文のみ、 2 行 / 200 字に丸める", () => {
    const long = Array.from({ length: 6 }, (_, i) => `line${i + 1} $x = Get-Something`).join("\n");
    const out = summarizeToolInput("PowerShell", { command: long, description: "desc" });
    expect(out.split("\n")).toHaveLength(3); // 2 行 + 省略記号
    expect(out.endsWith("…")).toBe(true);
    expect(out).toContain("line1");
    expect(out).toContain("line2");
    expect(out).not.toContain("line3");
  });

  it("200 字超の 1 行コマンドは文字数で丸める", () => {
    const out = summarizeToolInput("Bash", { command: "x".repeat(500) });
    expect(out.length).toBeLessThanOrEqual(201); // 200 + …
    expect(out.endsWith("…")).toBe(true);
  });

  it("Edit/Write はファイルパスのみ (本文は載せない)", () => {
    const out = summarizeToolInput("Write", {
      file_path: "E:/Document/Ars/Concordia/src/app.ts",
      content: "very long body\n".repeat(100),
    });
    expect(out).toBe("E:/Document/Ars/Concordia/src/app.ts");
  });

  it("WebFetch は URL、 WebSearch は query", () => {
    expect(summarizeToolInput("WebFetch", { url: "https://example.com/x" })).toBe("https://example.com/x");
    expect(summarizeToolInput("WebSearch", { query: "concordia perf" })).toBe("concordia perf");
  });

  it("未知ツールは代表フィールド → 無ければ 1 行 JSON", () => {
    expect(summarizeToolInput("SomeTool", { command: "run it" })).toBe("run it");
    const out = summarizeToolInput("SomeTool", { a: 1 });
    expect(out).toBe('{"a":1}');
  });

  it("要点フィールドが無い/空なら 1 行 JSON に落ちる", () => {
    expect(summarizeToolInput("Bash", {})).toBe("{}");
    expect(summarizeToolInput("Bash", { command: "  " })).toBe('{"command":"  "}');
    expect(summarizeToolInput("Bash", null)).toBe("null");
  });
});

describe("dispatchPermissionInteraction: only the owner may answer a tool permission card", () => {
  const OWNER = "100000000000000001";
  const TRUSTED = "100000000000000002";
  const OTHER = "100000000000000003";

  function setup(userId: string, isOwnerUser: ((id: string) => boolean) | undefined) {
    const store = new Map([["tok", { sessionId: "session-1", requestId: "req-1", toolName: "Bash", createdAt: Date.now() }]]);
    const fetchMock = vi.fn(async () => new Response("{}", { status: 200 }));
    vi.stubGlobal("fetch", fetchMock);
    const interaction = {
      customId: "perm:allow:tok",
      user: { id: userId, tag: "user#0001" },
      message: { embeds: [] },
      isButton: () => true,
      reply: vi.fn(async () => undefined),
      deferUpdate: vi.fn(async () => undefined),
      editReply: vi.fn(async () => undefined),
      followUp: vi.fn(async () => undefined),
    };
    const deps = { permissionActions: store, concordiaUrl: "http://concordia.test", isOwnerUser };
    return { interaction, deps, fetchMock, store };
  }

  afterEach(() => vi.unstubAllGlobals());

  it("forwards the owner's decision to Concordia", async () => {
    const { interaction, deps, fetchMock, store } = setup(OWNER, (id) => id === OWNER);
    await dispatchPermissionInteraction(interaction as never, deps as never);
    expect(fetchMock).toHaveBeenCalledOnce();
    expect(JSON.parse(String((fetchMock.mock.calls[0] as unknown as [string, RequestInit])[1].body)))
      .toMatchObject({ request_id: "req-1", decision: "allow", reason: `discord:${OWNER}` });
    expect(store.has("tok")).toBe(false);
  });

  it.each([
    ["a trusted sender", TRUSTED, (id: string) => id === OWNER],
    ["someone else", OTHER, (id: string) => id === OWNER],
    ["anyone when no owner judge is wired", OWNER, undefined],
  ])("refuses %s without answering", async (_label, userId, isOwnerUser) => {
    const { interaction, deps, fetchMock, store } = setup(userId, isOwnerUser);
    await dispatchPermissionInteraction(interaction as never, deps as never);
    expect(fetchMock).not.toHaveBeenCalled();
    expect(interaction.deferUpdate).not.toHaveBeenCalled();
    expect(interaction.reply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("持ち主だけ"), ephemeral: true }));
    expect(store.has("tok")).toBe(true);
  });
});
