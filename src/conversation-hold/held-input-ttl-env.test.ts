import { describe, expect, it, vi } from "vitest";
import { DEFAULT_HELD_INPUT_TTL_MS } from "./held-input-store.js";
import { HELD_INPUT_TTL_ENV, loadHeldInputTtlMs, MAX_HELD_INPUT_TTL_MS } from "./held-input-ttl-env.js";

describe("保留中の入力の保存期間の env", () => {
  it("defaults to 24 hours and reads hours", () => {
    expect(loadHeldInputTtlMs({})).toBe(DEFAULT_HELD_INPUT_TTL_MS);
    expect(loadHeldInputTtlMs({ [HELD_INPUT_TTL_ENV]: "2" })).toBe(2 * 60 * 60 * 1000);
    expect(loadHeldInputTtlMs({ [HELD_INPUT_TTL_ENV]: "1000" })).toBe(MAX_HELD_INPUT_TTL_MS);
  });

  it("warns and falls back on an unreadable value", () => {
    const warn = vi.fn();
    expect(loadHeldInputTtlMs({ [HELD_INPUT_TTL_ENV]: "-1" }, { warn })).toBe(DEFAULT_HELD_INPUT_TTL_MS);
    expect(warn).toHaveBeenCalledOnce();
  });
});
