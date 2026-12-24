import { describe, expect, it } from "vitest";
import { TENDENTIA_CALLER_TOKEN_ENV, tendentiaCallerVerified, takeTendentiaCallerTokenFromEnv } from "./tendentia-caller-token.js";

const TOKEN = "a".repeat(40);

describe("tendentia caller token (spec/feature/tendentia-grok-delegation.md)", () => {
  it("env から取り出して、大文字小文字の違う写しも含めて消す", () => {
    const env: NodeJS.ProcessEnv = { [TENDENTIA_CALLER_TOKEN_ENV]: ` ${TOKEN} `, concordia_tendentia_token: "other" };
    expect(takeTendentiaCallerTokenFromEnv(env)).toBe(TOKEN);
    expect(Object.keys(env)).toEqual([]);
  });

  it("空・短すぎる値は未設定として扱う (消すのは同じ)", () => {
    const env: NodeJS.ProcessEnv = { [TENDENTIA_CALLER_TOKEN_ENV]: "short" };
    expect(takeTendentiaCallerTokenFromEnv(env)).toBeNull();
    expect(env[TENDENTIA_CALLER_TOKEN_ENV]).toBeUndefined();
    expect(takeTendentiaCallerTokenFromEnv({})).toBeNull();
  });

  it("一致したときだけ true。設定が無ければ何を出しても false", () => {
    expect(tendentiaCallerVerified(TOKEN, TOKEN)).toBe(true);
    expect(tendentiaCallerVerified(` ${TOKEN} `, TOKEN)).toBe(true);
    expect(tendentiaCallerVerified("b".repeat(40), TOKEN)).toBe(false);
    expect(tendentiaCallerVerified(undefined, TOKEN)).toBe(false);
    expect(tendentiaCallerVerified(TOKEN, null)).toBe(false);
  });
});
