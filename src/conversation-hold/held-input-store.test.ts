import { describe, expect, it } from "vitest";
import { createHeldInputStore, HELD_INPUT_MAX_TEXT, type HeldInputDraft } from "./held-input-store.js";

const draft = (messageId: string, overrides: Partial<HeldInputDraft> = {}): HeldInputDraft => ({
  platform: "discord", channelId: "c1", messageId, target: { kind: "session", sessionId: "s1" },
  authorId: "u2", authorLabel: "someone", authority: "other", text: "body", attachmentCount: 0, ...overrides,
});

describe("保留中の入力の置き場所", () => {
  it("keeps an entry until it is taken, and only once", () => {
    const store = createHeldInputStore();
    store.hold(draft("m1"));
    expect(store.find("discord", "c1", "m1")?.text).toBe("body");
    expect(store.find("slack", "c1", "m1")).toBeNull();
    expect(store.take("discord", "c1", "m1")?.authorId).toBe("u2");
    expect(store.take("discord", "c1", "m1")).toBeNull();
  });

  it("forgets entries after the TTL, by lookup and by sweep", () => {
    let now = 0;
    const store = createHeldInputStore({ ttlMs: 1000, now: () => now });
    store.hold(draft("m1"));
    store.hold(draft("m2"));
    now = 999;
    expect(store.size()).toBe(2);
    now = 1000;
    expect(store.sweep()).toBe(2);
    expect(store.find("discord", "c1", "m1")).toBeNull();
  });

  it("drops the oldest entries over the limit and truncates long bodies", () => {
    const store = createHeldInputStore({ limit: 2 });
    store.hold(draft("m1"));
    store.hold(draft("m2"));
    store.hold(draft("m3", { text: "あ".repeat(HELD_INPUT_MAX_TEXT + 10) }));
    expect(store.find("discord", "c1", "m1")).toBeNull();
    expect(Array.from(store.find("discord", "c1", "m3")!.text)).toHaveLength(HELD_INPUT_MAX_TEXT);
  });
});
