import { vi, describe, it, expect, beforeEach } from "vitest";
import { randomBytes } from "node:crypto";
import { makeTestDb, testSlackConfig } from "../../tests/helpers/db.js";
import type { SlackConfigRepo } from "../db/slack-config-repo.js";
import { SecretBox, isEncrypted } from "../shared/secret-box.js";
import { getSlackMemberMap, resolveSlackConfig, setSlackConfig, setSlackMemberMap, slackConfigStatus } from "./config.js";

let repo: SlackConfigRepo;
let box: SecretBox;

beforeEach(async () => {
  const db = makeTestDb();
  repo = await testSlackConfig(db);
  box = new SecretBox(randomBytes(32));
});

const EMPTY_ENV = {} as NodeJS.ProcessEnv;

describe("slack/config", () => {
  it("stores every UI setting encrypted at rest and resolves it decrypted", async () => {
    await setSlackConfig(repo, box, { enabled: true, channelId: "C-DB", botToken: "xoxb-a", appToken: "xapp-b" });

    // DB の生値はすべて暗号化されており、平文の UI 設定を含まない。
    const rawBot = repo.get("bot_token_enc");
    expect(isEncrypted(rawBot)).toBe(true);
    expect(rawBot).not.toContain("xoxb-a");
    expect(isEncrypted(repo.get("enabled"))).toBe(true);
    expect(isEncrypted(repo.get("channel_id"))).toBe(true);

    const resolved = resolveSlackConfig(repo, box, EMPTY_ENV);
    expect(resolved.enabled).toBe(true);
    expect(resolved.channelId).toBe("C-DB");
    expect(resolved.botToken).toBe("xoxb-a");
    expect(resolved.appToken).toBe("xapp-b");
  });

  it("member map is stored encrypted, read back, and cleared by an empty list", async () => {
    const entries = [{ discord_user_id: "111111111111", slack_user_id: "UAAAA1111" }];
    expect(await setSlackMemberMap(repo, box, entries)).toEqual(entries);
    const raw = repo.get("member_map_enc");
    expect(isEncrypted(raw)).toBe(true);
    expect(raw).not.toContain("UAAAA1111");
    expect(getSlackMemberMap(repo, box)).toEqual(entries);

    await setSlackMemberMap(repo, box, []);
    expect(repo.get("member_map_enc")).toBeNull();
    expect(getSlackMemberMap(repo, box)).toEqual([]);
  });

  it("DB values take precedence over env", async () => {
    const env = {
      CONCORDIA_SLACK_ENABLED: "1",
      CONCORDIA_SLACK_CHANNEL_ID: "C-ENV",
      CONCORDIA_SLACK_BOT_TOKEN: "xoxb-env",
      CONCORDIA_SLACK_APP_TOKEN: "xapp-env",
    } as unknown as NodeJS.ProcessEnv;

    await setSlackConfig(repo, box, { channelId: "C-DB", botToken: "xoxb-db" });
    const resolved = resolveSlackConfig(repo, box, env);
    expect(resolved.channelId).toBe("C-DB"); // DB
    expect(resolved.botToken).toBe("xoxb-db"); // DB
    expect(resolved.appToken).toBe("xapp-env"); // env fallback (DB 未設定)
  });

  it("clearing a field (empty string) falls back to env", async () => {
    const env = { CONCORDIA_SLACK_CHANNEL_ID: "C-ENV" } as unknown as NodeJS.ProcessEnv;
    await setSlackConfig(repo, box, { channelId: "C-DB" });
    expect(resolveSlackConfig(repo, box, env).channelId).toBe("C-DB");
    await setSlackConfig(repo, box, { channelId: "" }); // クリア
    expect(repo.get("channel_id")).toBeNull();
    expect(resolveSlackConfig(repo, box, env).channelId).toBe("C-ENV");
  });

  it("undefined leaves a field untouched", async () => {
    await setSlackConfig(repo, box, { botToken: "xoxb-keep" });
    await setSlackConfig(repo, box, { channelId: "C-1" }); // botToken は触らない
    expect(resolveSlackConfig(repo, box, EMPTY_ENV).botToken).toBe("xoxb-keep");
  });

  it("status redacts token values and reports source", async () => {
    await setSlackConfig(repo, box, { enabled: true, channelId: "C-DB", botToken: "xoxb-a" });
    const st = slackConfigStatus(repo, box, EMPTY_ENV);
    expect(st.bot_token_set).toBe(true);
    expect(st.app_token_set).toBe(false);
    expect(st.source.bot_token).toBe("db");
    expect(st.source.app_token).toBe("none");
    // token 値が status に漏れていないこと
    expect(JSON.stringify(st)).not.toContain("xoxb-a");
  });

  it("migrates legacy plaintext values when they are read", async () => {
    await repo.set("channel_id", "C-LEGACY");
    expect(resolveSlackConfig(repo, box, EMPTY_ENV).channelId).toBe("C-LEGACY");
    await vi.waitFor(() => expect(isEncrypted(repo.get("channel_id"))).toBe(true));
  });
});
