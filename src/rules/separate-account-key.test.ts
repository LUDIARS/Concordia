import { beforeEach, describe, expect, it } from "vitest";
import {
  resetSeparateAccountKeysForTest,
  sealSeparateAccountKeys,
  separateAccountAnthropicKey,
  separateAccountKeyPresence,
  separateAccountKeyPresenceEnv,
  separateAccountOpenAiKey,
} from "./separate-account-key.js";

// キーはテスト用の仮の値で、 実在のキーではない。

describe("separate account key adapter", () => {
  beforeEach(() => resetSeparateAccountKeysForTest());

  it("reads the keys once and removes them from the environment so children cannot inherit them", () => {
    const env: NodeJS.ProcessEnv = { CONCORDIA_ANTHROPIC_API_KEY: " test-anthropic-key ", CONCORDIA_OPENAI_API_KEY: "test-openai-key", PATH: "/bin" };
    sealSeparateAccountKeys(env);
    expect(env).toEqual({ PATH: "/bin" });
    expect(separateAccountAnthropicKey()).toBe("test-anthropic-key");
    expect(separateAccountOpenAiKey()).toBe("test-openai-key");
  });

  it("keeps the first value, fills a missing key later (.env after the early seal), and always strips the env", () => {
    const env: NodeJS.ProcessEnv = { CONCORDIA_ANTHROPIC_API_KEY: "test-vault-key" };
    sealSeparateAccountKeys(env);
    env.CONCORDIA_ANTHROPIC_API_KEY = "test-dotenv-key";
    env.CONCORDIA_OPENAI_API_KEY = "test-dotenv-openai";
    sealSeparateAccountKeys(env);
    expect(env.CONCORDIA_ANTHROPIC_API_KEY).toBeUndefined();
    expect(env.CONCORDIA_OPENAI_API_KEY).toBeUndefined();
    expect(separateAccountAnthropicKey()).toBe("test-vault-key");
    expect(separateAccountOpenAiKey()).toBe("test-dotenv-openai");
  });

  it("reports only whether keys are configured, with a placeholder for the settings page", () => {
    sealSeparateAccountKeys({ CONCORDIA_ANTHROPIC_API_KEY: "test-anthropic-key" });
    expect(separateAccountKeyPresence()).toEqual({ anthropic: true, openai: false });
    expect(separateAccountKeyPresenceEnv()).toEqual({ CONCORDIA_ANTHROPIC_API_KEY: "configured" });
  });

  it("treats a blank value as unset", () => {
    sealSeparateAccountKeys({ CONCORDIA_ANTHROPIC_API_KEY: "   " });
    expect(separateAccountAnthropicKey()).toBeNull();
    expect(separateAccountOpenAiKey()).toBeNull();
  });
});
