import { describe, expect, it } from "vitest";
import { deliverProgressStatusToDiscord, monitorRefreshMinutes } from "./progress-status-policy.js";

describe("progress status discord policy", () => {
  it("never delivers progress or status, even when a department turns output on", () => {
    expect(deliverProgressStatusToDiscord()).toBe(false);
  });

  it("does not refresh concordia-monitor when the interval is positive", () => {
    expect(monitorRefreshMinutes(10)).toBe(0);
    expect(monitorRefreshMinutes(0)).toBe(0);
  });
});
