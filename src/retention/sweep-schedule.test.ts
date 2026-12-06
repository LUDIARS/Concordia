import { describe, expect, it } from "vitest";

import { shouldRunRetentionSweep } from "./sweep-schedule.js";

const HOUR = 60 * 60 * 1000;
const NOW = 1_000 * HOUR;

describe("shouldRunRetentionSweep", () => {
  it("runs once per night inside the window", () => {
    expect(shouldRunRetentionSweep({ nowMs: NOW, inNightWindow: true, lastSuccessMs: NOW - 23 * HOUR, lastAttemptMs: null })).toBe(true);
    // 同じ夜に成功済みなら走らせない。
    expect(shouldRunRetentionSweep({ nowMs: NOW, inNightWindow: true, lastSuccessMs: NOW - HOUR, lastAttemptMs: NOW - HOUR })).toBe(false);
  });

  it("does not run outside the window unless the last success is older than 24 hours", () => {
    expect(shouldRunRetentionSweep({ nowMs: NOW, inNightWindow: false, lastSuccessMs: NOW - 12 * HOUR, lastAttemptMs: null })).toBe(false);
    expect(shouldRunRetentionSweep({ nowMs: NOW, inNightWindow: false, lastSuccessMs: NOW - 25 * HOUR, lastAttemptMs: null })).toBe(true);
  });

  it("runs when it has never succeeded, but waits an hour after a failed attempt", () => {
    expect(shouldRunRetentionSweep({ nowMs: NOW, inNightWindow: false, lastSuccessMs: null, lastAttemptMs: null })).toBe(true);
    expect(shouldRunRetentionSweep({ nowMs: NOW, inNightWindow: true, lastSuccessMs: null, lastAttemptMs: NOW - 10 * 60 * 1000 })).toBe(false);
    expect(shouldRunRetentionSweep({ nowMs: NOW, inNightWindow: true, lastSuccessMs: null, lastAttemptMs: NOW - 2 * HOUR })).toBe(true);
  });
});
