import { describe, expect, it } from "vitest";
import {
  buildDiscordWebhookIdentity,
  delegationEmojiAvatarUrl,
  friendlyModelName,
  sanitizeWebhookUsername,
} from "./webhook-identity.js";

describe("Discord webhook identity", () => {
  it("combines a friendly model name with the stable delegation call name", () => {
    expect(buildDiscordWebhookIdentity({
      model: "claude-fable-5",
      provider: "claude",
      callName: "impl-from-design",
      currentTask: "a less stable task summary",
      delegationEmoji: "🦸",
    })).toEqual({
      username: "[AI] Fable 5 · impl-from-design",
      avatarURL:
        "https://cdn.jsdelivr.net/gh/jdecked/twemoji@15.1.0/assets/72x72/1f9b8.png",
    });
  });

  it("falls back through current task, role, and provider", () => {
    expect(buildDiscordWebhookIdentity({
      model: "gpt-5.6-sol",
      currentTask: "  Fix   the forum surface  ",
      roleLabel: "worker",
    }).username).toBe("[AI] GPT-5.6 Sol · Fix the forum surface");
    expect(buildDiscordWebhookIdentity({
      provider: "codex-cli",
      roleLabel: "worker",
    }).username).toBe("[AI] Codex · worker");
  });

  it("keeps the composed username within Discord's 80-character limit", () => {
    const identity = buildDiscordWebhookIdentity({
      model: "gpt-5.6-terra",
      callName: "x".repeat(200),
    });
    expect(identity.username).toHaveLength(80);
    expect(identity.username).toMatch(/^\[AI\] GPT-5\.6 Terra · /);
  });

  it("uses readable names for known and generic models", () => {
    expect(friendlyModelName("claude-fable-5-1")).toBe("Fable 5.1");
    expect(friendlyModelName("claude-fable-5")).toBe("Fable 5");
    expect(friendlyModelName("claude-opus-5-5")).toBe("Opus 5.5");
    expect(friendlyModelName("claude-opus-5")).toBe("Opus 5");
    expect(friendlyModelName("gpt-5.6-luna")).toBe("GPT-5.6 Luna");
    expect(friendlyModelName("claude-custom-7")).toBe("Custom 7");
  });

  it("derives names from the ID shape without a per-model table", () => {
    expect(friendlyModelName("claude-haiku-4-5-20251001")).toBe("Haiku 4.5");
    expect(friendlyModelName("claude-sonnet-9-1")).toBe("Sonnet 9.1");
    expect(friendlyModelName("gpt-7.3-sol")).toBe("GPT-7.3 Sol");
    expect(friendlyModelName("gpt-5.5")).toBe("GPT-5.5");
    expect(friendlyModelName("sonnet")).toBe("Sonnet");
    expect(friendlyModelName("grok-4.7")).toBe("Grok 4.7");
    expect(friendlyModelName(null, "grok")).toBe("Grok");
    expect(friendlyModelName(null, "grok-cli")).toBe("Grok");
  });
});

describe("webhook username forbidden words (spec/feature/discord-relay-health.md CC-RLYH-08)", () => {
  it("replaces discord and clyde in any case", () => {
    expect(sanitizeWebhookUsername("Discord DISCORD discord")).toBe("ディスコード ディスコード ディスコード");
    expect(sanitizeWebhookUsername("a Clyde b")).toBe("a クライド b");
    expect(sanitizeWebhookUsername("Sonnet 5.5 · 配達の停止判定")).toBe("Sonnet 5.5 · 配達の停止判定");
  });

  it("builds an identity Discord accepts from the 2026-12-02 task name", () => {
    const identity = buildDiscordWebhookIdentity({
      model: "claude-sonnet-5-5",
      provider: "claude-code",
      currentTask: "[Cc] Discord の PowerShell 実行ツール (slash + 👈/🙏 リアクション、監査と機密ブロック)",
    });
    expect(identity.username).not.toMatch(/discord|clyde/i);
    expect(identity.username.length).toBeLessThanOrEqual(80);
    expect(identity.username).toContain("PowerShell");
  });
});

describe("delegation emoji avatar URL", () => {
  it("strips variation selectors", () => {
    expect(delegationEmojiAvatarUrl("❤️")).toBe(
      "https://cdn.jsdelivr.net/gh/jdecked/twemoji@15.1.0/assets/72x72/2764.png",
    );
  });

  it("preserves ZWJ sequences", () => {
    expect(delegationEmojiAvatarUrl("👩‍💻")).toBe(
      "https://cdn.jsdelivr.net/gh/jdecked/twemoji@15.1.0/assets/72x72/1f469-200d-1f4bb.png",
    );
  });

  it("omits unusable values", () => {
    expect(delegationEmojiAvatarUrl(null)).toBeNull();
    expect(delegationEmojiAvatarUrl("")).toBeNull();
    expect(delegationEmojiAvatarUrl("not-an-emoji")).toBeNull();
  });
});
