import { describe, expect, it } from "vitest";
import {
  GENERATED_INTERNAL_ACTOR_TOKEN_BYTES,
  INTERNAL_ACTOR_TOKEN_ENV,
  INTERNAL_ACTOR_TOKEN_HEADER,
  chatWorkerInternalActorTokenWarning,
  internalActorHeaders,
  internalActorVerified,
  resolveInternalActorToken,
  setOutboundInternalActorToken,
} from "./internal-actor-token.js";

// spec/feature/personal-contract-auto-stop.md「行為者の受け取り」: 本体だけで動かすなら設定不要、
// chat-worker を別に動かすときだけ両方に同じ値を入れる。
describe("resolveInternalActorToken", () => {
  it("env に値が無ければ 32 バイト以上の乱数で作り、env には入れない", () => {
    const env: NodeJS.ProcessEnv = {};
    const sizes: number[] = [];
    const resolved = resolveInternalActorToken(env, (size) => {
      sizes.push(size);
      return Buffer.alloc(size, 7);
    });
    expect(resolved.source).toBe("generated");
    expect(sizes).toEqual([GENERATED_INTERNAL_ACTOR_TOKEN_BYTES]);
    expect(GENERATED_INTERNAL_ACTOR_TOKEN_BYTES).toBeGreaterThanOrEqual(32);
    expect(resolved.token).toBe(Buffer.alloc(GENERATED_INTERNAL_ACTOR_TOKEN_BYTES, 7).toString("base64url"));
    expect(Object.values(env)).not.toContain(resolved.token);
    expect(env[INTERNAL_ACTOR_TOKEN_ENV]).toBeUndefined();
  });

  it("既定の乱数は起動ごとに違う値を作る", () => {
    const first = resolveInternalActorToken({});
    const second = resolveInternalActorToken({});
    expect(first.source).toBe("generated");
    expect(first.token).not.toBe(second.token);
    expect(Buffer.from(first.token, "base64url").length).toBe(GENERATED_INTERNAL_ACTOR_TOKEN_BYTES);
  });

  it("env に値があればそれを使い、env から消す (chat-worker を別に動かす構成)", () => {
    const env: NodeJS.ProcessEnv = { [INTERNAL_ACTOR_TOKEN_ENV]: "  shared-secret  " };
    const resolved = resolveInternalActorToken(env, () => {
      throw new Error("env に値があるときは乱数を作らない");
    });
    expect(resolved).toEqual({ token: "shared-secret", source: "env" });
    expect(env[INTERNAL_ACTOR_TOKEN_ENV]).toBeUndefined();
  });

  it("空白だけの env は未設定として乱数で作る", () => {
    const env: NodeJS.ProcessEnv = { [INTERNAL_ACTOR_TOKEN_ENV]: "   " };
    const resolved = resolveInternalActorToken(env, (size) => Buffer.alloc(size, 1));
    expect(resolved.source).toBe("generated");
    expect(env[INTERNAL_ACTOR_TOKEN_ENV]).toBeUndefined();
  });

  it("作った値を同じプロセスの Bot の adapter が送ると、受け口の照合を通る", () => {
    const { token } = resolveInternalActorToken({}, (size) => Buffer.alloc(size, 3));
    setOutboundInternalActorToken(token);
    try {
      const presented = internalActorHeaders()[INTERNAL_ACTOR_TOKEN_HEADER];
      expect(internalActorVerified(presented, token)).toBe(true);
    } finally {
      setOutboundInternalActorToken(null);
    }
  });
});

describe("chat-worker の内部トークン", () => {
  it("env の値なしの chat-worker は本体の乱数と一致せず断られ、起動ログで分かる", () => {
    const backend = resolveInternalActorToken({}, (size) => Buffer.alloc(size, 9));
    // chat-worker は env が無ければ何も送らない (自分では作らない)。
    expect(internalActorVerified(undefined, backend.token)).toBe(false);
    const warning = chatWorkerInternalActorTokenWarning(null);
    expect(warning).toContain(INTERNAL_ACTOR_TOKEN_ENV);
    expect(warning).toContain("refused");
  });

  it("env の値がある chat-worker は警告しない", () => {
    expect(chatWorkerInternalActorTokenWarning("shared-secret")).toBeNull();
  });
});
