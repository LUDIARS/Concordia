import { describe, expect, it } from "vitest";
import { REMOTE_CALLER_TOKEN_ENV, remoteCallerVerified, takeRemoteCallerTokenFromEnv } from "./remote-caller-token.js";

const TOKEN = "a".repeat(40);

describe("remote caller token (spec/feature/personal-contract-auto-stop.md)", () => {
  it("env から取り出して、大文字小文字の違う写しも含めて消す", () => {
    const env: NodeJS.ProcessEnv = { [REMOTE_CALLER_TOKEN_ENV]: ` ${TOKEN} `, concordia_remote_caller_token: "other" };
    expect(takeRemoteCallerTokenFromEnv(env)).toBe(TOKEN);
    expect(Object.keys(env)).toEqual([]);
  });

  it("空・短すぎる値は未設定として扱う (消すのは同じ)", () => {
    const env: NodeJS.ProcessEnv = { [REMOTE_CALLER_TOKEN_ENV]: "short" };
    expect(takeRemoteCallerTokenFromEnv(env)).toBeNull();
    expect(env[REMOTE_CALLER_TOKEN_ENV]).toBeUndefined();
    expect(takeRemoteCallerTokenFromEnv({})).toBeNull();
  });

  it("一致したときだけ true。設定が無ければ何を出しても false", () => {
    expect(remoteCallerVerified(TOKEN, TOKEN)).toBe(true);
    expect(remoteCallerVerified(` ${TOKEN} `, TOKEN)).toBe(true);
    expect(remoteCallerVerified("b".repeat(40), TOKEN)).toBe(false);
    expect(remoteCallerVerified(undefined, TOKEN)).toBe(false);
    expect(remoteCallerVerified(TOKEN, null)).toBe(false);
  });
});
