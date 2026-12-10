import { describe, expect, it } from "vitest";
import { KVS_HASHED_KEY_MAX_DAYS } from "../retention/not-covered.js";
import { internalId, KVS_KEYS, keyName, KvsSchemaError } from "./kvs-schema.js";

const HOUR = 3_600_000;

describe("KVS の許可リスト (SPEC-CC-KVS-SCHEMA)", () => {
  it("どの種類も TTL の範囲を持ち、 長くても 26 時間。 人ごとの HMAC のキーは 25 時間まで", () => {
    for (const [kind, spec] of Object.entries(KVS_KEYS)) {
      const [minimum, maximum] = spec.ttlMs;
      expect(minimum, kind).toBeGreaterThan(0);
      expect(maximum, kind).toBeGreaterThanOrEqual(minimum);
      expect(maximum, kind).toBeLessThanOrEqual(26 * HOUR);
    }
    expect(KVS_KEYS.consultLimitMark.ttlMs[1]).toBe(25 * HOUR);
    expect(KVS_KEYS.consultLimitMark.ttlMs[1]).toBeLessThanOrEqual(KVS_HASHED_KEY_MAX_DAYS * 24 * HOUR);
  });

  it("内部の ID は通し、 人の platform ID の形は通さない", () => {
    for (const ok of ["sess-1", "6f1c2e7a-1234-4abc-9def-0123456789ab", "run_42", "1234"]) expect(internalId(ok), ok).toBe(true);
    for (const bad of ["123456789012345678", "U0123ABCDE", "W12345678", "has space", "", "a/b", 5]) expect(internalId(bad), String(bad)).toBe(false);
  });

  it("id の要る種類は形を確かめ、 要らない種類は id を断る", () => {
    expect(keyName("speedLock", "codex-rate-limits")).toBe("lock:codex-rate-limits");
    expect(() => keyName("speedLock", "other")).toThrow(KvsSchemaError);
    expect(keyName("codexRateCache", null)).toBe("cache:codex-rate");
    expect(() => keyName("codexRateCache", "x")).toThrow(KvsSchemaError);
    expect(() => keyName("toString")).toThrow(/Unknown KVS key kind/);
  });
});
