import { describe, it, expect, vi } from "vitest";
import { createRemoteSessionSite, redactQuestion, splitForRelay, REMOTE_RELAY_CHUNK } from "./remote-session-site.js";
import { buildRemoteSpawnPayload, parseSiteEventPayload, remoteSpawnRequestFields, REMOTE_SPAWN_MAX_BODY } from "./remote-session-payload.js";
import { createRemoteThreadRegistry, REMOTE_THREAD_LIMIT } from "./remote-thread-registry.js";
import { readSourceChannel } from "./remote-session-wiring.js";
import { MemorySettingsStore } from "../admin/settings-store.js";

const GUILD = "111111111111111111";
const THREAD = "222222222222222222";
const USER = "333333333333333333";
const OTHER = "555555555555555555";
const ACTOR = { platform: "discord" as const, user_id: USER };
const OWNER_ONLY = (platform: string, userId: string) => (platform === "discord" && userId === USER ? "owner" as const : "other" as const);

function memoryStore() {
  const values = new Map<string, string>();
  return new MemorySettingsStore(values);
}

function setup(over: {
  spawnOk?: boolean;
  sessionId?: string | null;
  inputAuthority?: typeof OWNER_ONLY | null;
  workspace?: { ok: true; key: string; cwd: string } | { ok: false; error: string };
  now?: number;
  /** 宛先が個人契約のセッションか (既定は別アカウント = false)。 */
  personalContract?: boolean;
} = {}) {
  const registry = createRemoteThreadRegistry(memoryStore(), "k");
  const spawn = vi.fn(async () => (over.spawnOk === false ? { ok: false, error: "x" } : { ok: true }));
  const inject = vi.fn();
  const egress: { channelId: string; text: string }[] = [];
  const resolveWorkspace = vi.fn(async (_key: string | undefined) => over.workspace ?? { ok: true as const, key: "Cc", cwd: "/site/Cc" });
  const site = createRemoteSessionSite({ now: () => over.now ?? 0,
    registry,
    buildPrompt: (title, body, rules) => `${title}|${body}|${rules.join(",")}`,
    spawn,
    resolveWorkspace,
    ...(over.inputAuthority === null ? {} : { inputAuthority: over.inputAuthority ?? OWNER_ONLY }),
    findSessionByChannel: () => (over.sessionId === undefined ? "sess-1" : over.sessionId),
    channelOfSession: (sessionId) => (sessionId === "sess-1" ? THREAD : null),
    runsOnPersonalContract: () => over.personalContract ?? false,
    inject,
    requestEgress: async (input) => { egress.push(input); return { ok: true }; },
    log: { info: () => undefined, warn: () => undefined },
  });
  return { site, registry, spawn, inject, egress, resolveWorkspace };
}

const spawnPayload = () => buildRemoteSpawnPayload({
  guildId: GUILD, channelId: THREAD, authorId: USER, title: "[Cc] 作業", body: "本文", runtimeRules: ["rule-a"], actor: ACTOR, ts: 100,
});
const ingressPayload = (extra: Record<string, unknown> = {}) => ({
  type: "ingress", guild_id: GUILD, channel_id: THREAD, message_id: "444444444444444444", author_id: USER, author_label: "operator", text: "続けて", ts: 1, expires_at: 600, actor: ACTOR, ...extra,
});

describe("remote session payload", () => {
  it("builds and parses spawn / ingress, rejecting unknown or broken payloads", () => {
    const payload = buildRemoteSpawnPayload({ guildId: GUILD, channelId: THREAD, authorId: null, title: "t", body: "x".repeat(REMOTE_SPAWN_MAX_BODY + 10), runtimeRules: [], actor: null, ts: 1 });
    expect(payload.body).toHaveLength(REMOTE_SPAWN_MAX_BODY);
    expect(parseSiteEventPayload(payload)).toEqual(payload);
    expect(parseSiteEventPayload({ type: "ingress", guild_id: GUILD, channel_id: THREAD, message_id: "444444444444444444", author_id: USER, author_label: "operator", text: "hi", ts: 1 })?.type).toBe("ingress");
    expect(parseSiteEventPayload({ type: "spawn", guild_id: "bad" })).toBeNull();
    expect(parseSiteEventPayload({ type: "other" })).toBeNull();
    expect(parseSiteEventPayload(null)).toBeNull();
  });
});

describe("HQ cannot choose the site's working directory (C4)", () => {
  it("drops cwd from the HQ payload and from the spawn-session fields", () => {
    const payload = buildRemoteSpawnPayload({
      guildId: GUILD, channelId: THREAD, authorId: USER, title: "t", body: "b", runtimeRules: [], actor: ACTOR, ts: 1,
      options: { project: "Concordia", cwd: "C:/Users/someone" },
    });
    expect(payload.options).toEqual({ project: "Concordia" });
    // 古い本社は cwd を送ってくる。 拠点は読み捨てて spawn-session へも渡さない。
    expect(remoteSpawnRequestFields({ project: "Concordia", cwd: "C:/Users/someone", provider: "claude" })).toEqual({ provider: "claude" });
  });

  it("spawns in the workspace the site picked from its allowlist, not the HQ-sent cwd", async () => {
    const h = setup({ workspace: { ok: true, key: "Concordia", cwd: "/site/Concordia" } });
    await h.site.handleEvent({ ...spawnPayload(), options: { project: "Concordia", cwd: "C:/elsewhere" } });
    expect(h.resolveWorkspace).toHaveBeenCalledWith("Concordia");
    expect(h.spawn).toHaveBeenCalledWith(expect.objectContaining({ cwd: "/site/Concordia" }));
  });

  it("refuses the spawn and lets a resend retry when the key is not in the allowlist", async () => {
    const h = setup({ workspace: { ok: false, error: "作業場所 `X` は拠点の許可リストにありません" } });
    await h.site.handleEvent(spawnPayload());
    expect(h.spawn).not.toHaveBeenCalled();
    expect(h.egress.at(-1)?.text).toContain("許可リストにありません");
    expect(h.registry.find(THREAD)).toBeNull();
  });
});

describe("site-side owner check (C3)", () => {
  it("spawns only for the site owner", async () => {
    const h = setup();
    await h.site.handleEvent(buildRemoteSpawnPayload({
      guildId: GUILD, channelId: THREAD, authorId: OTHER, title: "t", body: "b", runtimeRules: [], actor: { platform: "discord", user_id: OTHER }, ts: 1,
    }));
    expect(h.spawn).not.toHaveBeenCalled();
    expect(h.egress.at(-1)?.text).toContain("持ち主ではない");
    // 断ったスレッドは台帳に残し、 再送に断りを返し直さない (低: 照合の拒否通知を重複判定の後へ)。
    const notices = h.egress.length;
    await h.site.handleEvent(buildRemoteSpawnPayload({
      guildId: GUILD, channelId: THREAD, authorId: OTHER, title: "t", body: "b", runtimeRules: [], actor: { platform: "discord", user_id: OTHER }, ts: 1,
    }));
    expect(h.egress).toHaveLength(notices);
    expect(h.spawn).not.toHaveBeenCalled();
  });

  it("refuses an expired spawn queued while the site was offline, and one without expires_at (high 3)", async () => {
    const late = setup({ now: 10_000_000 });
    await late.site.handleEvent(spawnPayload());
    expect(late.spawn).not.toHaveBeenCalled();
    expect(late.egress.at(-1)?.text).toContain("時間が経っている");
    const legacy = setup();
    const { expires_at: _expires, ...noExpiry } = spawnPayload();
    await legacy.site.handleEvent(noExpiry);
    expect(legacy.spawn).not.toHaveBeenCalled();
  });

  it("refuses actors from platforms other than Discord (high 3)", async () => {
    const h = setup();
    await h.site.handleEvent({ ...spawnPayload(), actor: { platform: "slack", user_id: "U0000000" } });
    expect(h.spawn).not.toHaveBeenCalled();
    expect(h.egress.at(-1)?.text).toContain("Discord 以外");
  });

  it("refuses a spawn without actor (old HQ) even when author_id is the owner", async () => {
    const h = setup();
    const { actor: _actor, ...legacy } = spawnPayload();
    await h.site.handleEvent(legacy);
    expect(h.spawn).not.toHaveBeenCalled();
    expect(h.egress.at(-1)?.text).toContain("本社の Cc を更新");
  });

  it("refuses when actor and author_id disagree", async () => {
    const h = setup();
    await h.site.handleEvent({ ...spawnPayload(), author_id: OTHER });
    expect(h.spawn).not.toHaveBeenCalled();
  });

  it("refuses everything when the site has no owner resolver (fail-closed)", async () => {
    const h = setup({ inputAuthority: null });
    await h.site.handleEvent(spawnPayload());
    expect(h.spawn).not.toHaveBeenCalled();
  });

  it("injects replies and answers only from the site owner", async () => {
    const h = setup();
    await h.site.handleEvent(spawnPayload());
    h.egress.length = 0;
    await h.site.handleEvent(ingressPayload({ author_id: OTHER, actor: { platform: "discord", user_id: OTHER } }));
    const { actor: _actor, ...legacy } = ingressPayload({ message_id: "666666666666666666" });
    await h.site.handleEvent(legacy);
    expect(h.inject).not.toHaveBeenCalled();
    expect(h.egress.map((e) => e.text)).toEqual([expect.stringContaining("持ち主ではない"), expect.stringContaining("本社の Cc を更新")]);
    await h.site.handleEvent(ingressPayload());
    expect(h.inject).toHaveBeenCalledTimes(1);
  });
});

describe("remote thread registry", () => {
  it("forgets an entry so the thread can be recorded again", async () => {
    const registry = createRemoteThreadRegistry(memoryStore(), "k");
    await registry.record("1", { guildId: GUILD, siteId: null, at: 1 });
    await registry.forget("1");
    await registry.forget("missing");
    expect(registry.find("1")).toBeNull();
    expect(await registry.record("1", { guildId: GUILD, siteId: null, at: 2 })).toBe(true);
  });

  it("records once and keeps only the newest entries", async () => {
    const registry = createRemoteThreadRegistry(memoryStore(), "k");
    expect(await registry.record("1", { guildId: GUILD, siteId: "s", at: 1 })).toBe(true);
    expect(await registry.record("1", { guildId: GUILD, siteId: "s", at: 2 })).toBe(false);
    for (let i = 0; i < REMOTE_THREAD_LIMIT + 5; i += 1) await registry.record(`c${i}`, { guildId: GUILD, siteId: null, at: 10 + i });
    expect(registry.find("1")).toBeNull();
    expect(registry.find(`c${REMOTE_THREAD_LIMIT + 4}`)?.guildId).toBe(GUILD);
  });
});

describe("remote session site", () => {
  it("spawns once per thread with the forum prompt and reports the result to the thread", async () => {
    const h = setup();
    await h.site.handleEvent(spawnPayload());
    await h.site.handleEvent(spawnPayload()); // at-least-once 再送
    expect(h.spawn).toHaveBeenCalledTimes(1);
    expect(h.spawn).toHaveBeenCalledWith({ guildId: GUILD, channelId: THREAD, authorId: USER, prompt: expect.stringContaining("[Cc] 作業|本文|rule-a"), cwd: "/site/Cc" });
    // 許可リストの場所の外で作業しない制限文を先頭に付ける (中 8)。
    expect((h.spawn.mock.calls[0] as unknown as [{ prompt: string }])[0].prompt).toMatch(/^## 作業範囲の制限[\s\S]*cwd \(\/site\/Cc\) 配下のみ/);
    expect(h.egress).toEqual([{ guildId: GUILD, channelId: THREAD, text: expect.stringContaining("起動しました") }]);
  });

  it("reports a spawn failure to the thread and lets a resend retry the spawn", async () => {
    const h = setup({ spawnOk: false });
    await h.site.handleEvent(spawnPayload());
    expect(h.egress[0]?.text).toContain("失敗");
    expect(h.registry.find(THREAD)).toBeNull();
    await h.site.handleEvent(spawnPayload());
    expect(h.spawn).toHaveBeenCalledTimes(2);
  });

  it("injects replies as human input, skipping the starter post and unknown threads", async () => {
    const h = setup();
    const reply = (messageId: string, channelId = THREAD) => ingressPayload({ message_id: messageId, channel_id: channelId });
    await h.site.handleEvent(reply("444444444444444444")); // 未起動スレッド
    await h.site.handleEvent(spawnPayload());
    await h.site.handleEvent(reply(THREAD)); // forum の最初の投稿
    await h.site.handleEvent(reply("444444444444444444"));
    expect(h.inject).toHaveBeenCalledTimes(1);
    expect(h.inject).toHaveBeenCalledWith({ sessionId: "sess-1", text: "続けて", source: `discord:${USER}:444444444444444444` });
  });

  it("tells the thread when no session is running yet", async () => {
    const h = setup({ sessionId: null });
    await h.site.handleEvent(spawnPayload());
    await h.site.handleEvent(ingressPayload({ text: "x" }));
    expect(h.inject).not.toHaveBeenCalled();
    expect(h.egress.at(-1)?.text).toContain("準備中");
  });

  it("relays only assistant messages of remote threads, split into chunks", async () => {
    const h = setup();
    await h.site.relaySessionMessage({ sessionId: "sess-1", authorType: "assistant", content: "before spawn" });
    expect(h.egress).toEqual([]);
    await h.site.handleEvent(spawnPayload());
    h.egress.length = 0;
    await h.site.relaySessionMessage({ sessionId: "sess-1", authorType: "user", content: "echo" });
    await h.site.relaySessionMessage({ sessionId: "other", authorType: "assistant", content: "other" });
    await h.site.relaySessionMessage({ sessionId: "sess-1", authorType: "assistant", content: "a".repeat(REMOTE_RELAY_CHUNK + 1) });
    expect(h.egress.map((item) => item.text.length)).toEqual([REMOTE_RELAY_CHUNK, 1]);
    expect(splitForRelay("  ")).toEqual([]);
    expect(readSourceChannel(JSON.stringify({ discord_source_channel_id: THREAD }))).toBe(THREAD);
    expect(readSourceChannel("broken")).toBeNull();
  });

  // 秘密の形の文字列はソースに字面で書かず、 実行時に組み立てる (流出検査に掛からないように)。
  const CLOUD_KEY = "AK" + "IA" + "X".repeat(16);
  const PASSWORD = "fixture-pass";
  const CONNECTION = `postgres://admin:${PASSWORD}@db.example.invalid/app`;

  it("redacts the question card's prompt and option labels (再レビュー 低)", () => {
    const redacted = redactQuestion({
      question_id: 1, prompt: `${CLOUD_KEY} を使う?`,
      options: [{ label: CONNECTION, description: CLOUD_KEY }, { label: "いいえ" }],
    });
    const serialized = JSON.stringify(redacted);
    expect(serialized).not.toContain(CLOUD_KEY);
    expect(serialized).not.toContain(PASSWORD);
    expect(redacted.options[1]).toEqual({ label: "いいえ" });
  });

  it("redacts secrets before relaying a session message to HQ (high 4)", async () => {
    const h = setup();
    await h.site.handleEvent(spawnPayload());
    h.egress.length = 0;
    await h.site.relaySessionMessage({ sessionId: "sess-1", authorType: "assistant", content: `key ${CLOUD_KEY} and ${CONNECTION}` });
    const text = h.egress.map((item) => item.text).join("");
    expect(text).not.toContain(CLOUD_KEY);
    expect(text).not.toContain(PASSWORD);
    expect(text).toContain("[REDACTED");
  });
});

describe("remote spawn options (/spawn site:, 2026-10-07)", () => {
  it("carries spawn options through the payload and drops unknown or empty options", () => {
    const payload = buildRemoteSpawnPayload({
      guildId: GUILD, channelId: THREAD, authorId: USER, title: "t", body: "b", runtimeRules: [], actor: ACTOR, ts: 1,
      options: { provider: "codex", project: "Pa", effort: "high", branch: "main" },
    });
    expect(parseSiteEventPayload(payload)).toMatchObject({ options: { provider: "codex", project: "Pa", effort: "high", branch: "main" } });
    expect(buildRemoteSpawnPayload({ guildId: GUILD, channelId: THREAD, authorId: null, title: "t", body: "", runtimeRules: [], actor: null, ts: 1, options: {} }))
      .not.toHaveProperty("options");
    // 古い拠点 / 新しい本社の差: 知らないキーは読み捨てる。
    expect(parseSiteEventPayload({ ...payload, extra: 1 })).not.toHaveProperty("extra");
  });

  it("maps options to spawn-session fields with provider-specific effort keys", () => {
    expect(remoteSpawnRequestFields({ provider: "claude", effort: "max", project: "Mp", template: "opus", inject_prompt: false }))
      .toEqual({ provider: "claude", template: "opus", inject_prompt: false, options: { effort: "max" } });
    expect(remoteSpawnRequestFields({ provider: "codex", effort: "low" })).toEqual({ provider: "codex", options: { model_reasoning_effort: "low" } });
    expect(remoteSpawnRequestFields(undefined)).toEqual({});
  });

  it("passes the options to the site's spawn", async () => {
    const { site, spawn } = setup();
    await site.handleEvent(buildRemoteSpawnPayload({
      guildId: GUILD, channelId: THREAD, authorId: USER, title: "t", body: "b", runtimeRules: [], actor: ACTOR, ts: 1, options: { project: "Pa" },
    }));
    expect(spawn).toHaveBeenCalledWith(expect.objectContaining({ options: { project: "Pa" } }));
  });
});
