import { describe, expect, it } from "vitest";
import {
  isSeparateAccountUnconfigured,
  PINNED_CLAUDE_SETTINGS,
  redactSecrets,
  separateAccountClaudeLaunch,
  separateAccountCodexLaunch,
  withoutAuthEnv,
} from "./separate-account-auth.js";

// キーはテスト用の仮の値で、 実在のキーではない。
const KEY = "test-anthropic-key";
const CONFIG_DIR = "C:/tmp/cc-oneshot-claude-x";

const parentEnv = (): NodeJS.ProcessEnv => ({
  PATH: "/bin",
  CLAUDE_CODE_GIT_BASH_PATH: "C:/Git/bin/bash.exe",
  CLAUDE_CODE_MAX_OUTPUT_TOKENS: "8000",
  CLAUDE_CONFIG_DIR: "C:/Users/someone/.claude",
  CLAUDECODE: "1",
  ANTHROPIC_API_KEY: "parent-key",
  ANTHROPIC_AUTH_TOKEN: "parent-bearer",
  ANTHROPIC_BASE_URL: "http://proxy.invalid",
  ANTHROPIC_VERTEX_PROJECT_ID: "someone",
  CLAUDE_CODE_OAUTH_TOKEN: "personal-oauth",
  CLAUDE_CODE_OAUTH_REFRESH_TOKEN: "personal-refresh",
  CLAUDE_CODE_SESSION_ACCESS_TOKEN: "session-token",
  CLAUDE_CODE_USE_BEDROCK: "1",
  AWS_BEARER_TOKEN_BEDROCK: "bedrock-bearer",
  CONCORDIA_ANTHROPIC_API_KEY: KEY,
  CONCORDIA_OPENAI_API_KEY: "test-openai-key",
  OPENAI_API_KEY: "parent-openai",
  CODEX_HOME: "C:/Users/someone/.codex",
});

const launch = (apiKey: string | null | undefined, args: string[] = ["-p"]) =>
  separateAccountClaudeLaunch({ apiKey, args, env: parentEnv(), configDir: CONFIG_DIR });

describe("separateAccountClaudeLaunch", () => {
  it("fails closed without a key (missing, empty or malformed) and never echoes a value", () => {
    for (const apiKey of [undefined, null, "", "   ", "two words"]) {
      const result = launch(apiKey);
      expect(result.ok).toBe(false);
      if (result.ok) continue;
      expect(result.reason).toBe("separate_account_unconfigured");
      expect(result.message).toContain("CONCORDIA_ANTHROPIC_API_KEY");
      expect(result.message).not.toContain("parent-key");
      expect(isSeparateAccountUnconfigured(result.message)).toBe(true);
    }
  });

  it("puts --bare, no session persistence, no setting sources and pinned settings right after -p", () => {
    const result = launch(` ${KEY} `, ["-p", "--tools=", "--safe-mode", "--bare"]);
    if (!result.ok) throw new Error("expected launch");
    expect(result.args).toEqual([
      "-p", "--bare", "--no-session-persistence", "--setting-sources", "", "--settings", PINNED_CLAUDE_SETTINGS,
      "--tools=", "--safe-mode",
    ]);
    // --bare と --safe-mode は併用できる (2026-12-06 実機で確認、 spec §8)。
    expect(result.args.filter((a) => a === "--bare")).toHaveLength(1);
  });

  it("pins provider-switching and endpoint env in --settings so setting files cannot redirect the key", () => {
    expect(JSON.parse(PINNED_CLAUDE_SETTINGS)).toEqual({
      env: { ANTHROPIC_BASE_URL: "", ANTHROPIC_AUTH_TOKEN: "", CLAUDE_CODE_USE_BEDROCK: "", CLAUDE_CODE_USE_VERTEX: "", CLAUDE_CODE_USE_FOUNDRY: "" },
    });
  });

  it("passes only the key, a Concordia-owned empty config dir and the subprocess env scrub", () => {
    const result = launch(KEY);
    if (!result.ok) throw new Error("expected launch");
    expect(result.env.ANTHROPIC_API_KEY).toBe(KEY);
    expect(result.env.CLAUDE_CONFIG_DIR).toBe(CONFIG_DIR);
    expect(result.env.CLAUDE_CODE_SUBPROCESS_ENV_SCRUB).toBe("1");
  });

  it("drops every other ANTHROPIC_/CLAUDE_ env (allow list), bearer tokens, OpenAI/Codex and Concordia's own key env", () => {
    const result = launch(KEY);
    if (!result.ok) throw new Error("expected launch");
    for (const name of [
      "ANTHROPIC_AUTH_TOKEN", "ANTHROPIC_BASE_URL", "ANTHROPIC_VERTEX_PROJECT_ID", "CLAUDE_CODE_OAUTH_TOKEN",
      "CLAUDE_CODE_OAUTH_REFRESH_TOKEN", "CLAUDE_CODE_SESSION_ACCESS_TOKEN", "CLAUDE_CODE_USE_BEDROCK", "CLAUDE_CODE_MAX_OUTPUT_TOKENS",
      "CLAUDECODE", "AWS_BEARER_TOKEN_BEDROCK", "CONCORDIA_ANTHROPIC_API_KEY", "CONCORDIA_OPENAI_API_KEY", "OPENAI_API_KEY", "CODEX_HOME",
    ]) expect(result.env[name]).toBeUndefined();
    expect(result.env).toMatchObject({ PATH: "/bin", CLAUDE_CODE_GIT_BASH_PATH: "C:/Git/bin/bash.exe" });
  });

  it("does not mutate the parent environment", () => {
    const env = parentEnv();
    separateAccountClaudeLaunch({ apiKey: KEY, args: ["-p"], env, configDir: CONFIG_DIR });
    withoutAuthEnv(env);
    expect(env).toEqual(parentEnv());
  });
});

describe("separateAccountCodexLaunch", () => {
  it("fails closed without a key", () => {
    const result = separateAccountCodexLaunch({ apiKey: null, args: ["exec", "-"], env: parentEnv(), codexHome: "C:/tmp/home" });
    expect(result).toMatchObject({ ok: false, reason: "separate_account_unconfigured" });
    if (!result.ok) expect(result.message).toContain("CONCORDIA_OPENAI_API_KEY");
  });

  it("uses a fresh CODEX_HOME, CODEX_API_KEY and file-only credential storage instead of the personal login", () => {
    const result = separateAccountCodexLaunch({ apiKey: "test-openai-key", args: ["exec", "--model", "m", "-"], env: parentEnv(), codexHome: "C:/tmp/home" });
    if (!result.ok) throw new Error("expected launch");
    expect(result.args).toEqual(["exec", "-c", 'cli_auth_credentials_store="file"', "--model", "m", "-"]);
    expect(result.env.CODEX_HOME).toBe("C:/tmp/home");
    expect(result.env.CODEX_API_KEY).toBe("test-openai-key");
    expect(result.env.OPENAI_API_KEY).toBeUndefined();
    expect(result.env.ANTHROPIC_API_KEY).toBeUndefined();
    expect(result.env.CONCORDIA_OPENAI_API_KEY).toBeUndefined();
  });
});

describe("redactSecrets", () => {
  it("hides the given key values and sk- style keys, including partially masked CLI echoes", () => {
    const text = "auth failed for test-openai-key; Incorrect API key provided: sk-inval***test. also sk-ant-invalid-test";
    const out = redactSecrets(text, ["test-openai-key"]);
    expect(out).not.toContain("test-openai-key");
    expect(out).not.toContain("sk-inval");
    expect(out).not.toContain("sk-ant-invalid-test");
    expect(out).toContain("Incorrect API key provided");
  });

  it("leaves ordinary text alone and ignores empty or very short secrets", () => {
    expect(redactSecrets("task-list ok", ["", "ok", null])).toBe("task-list ok");
  });
});
