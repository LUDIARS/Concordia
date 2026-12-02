import { describe, expect, it } from "vitest";
import { judgeRelayStall, RELAY_STALL_GRACE_SEC, RELAY_STALL_WINDOW_SEC } from "./stall-policy.js";

const NOW = 1_000_000;

describe("judgeRelayStall", () => {
  it("is ok when every expected message was delivered", () => {
    const result = judgeRelayStall({
      nowSec: NOW,
      expected: [{ id: 1, ts: NOW - 500, deliveredTs: NOW - 499 }],
      lastDeliveredTs: NOW - 499,
    });
    expect(result.state).toBe("ok");
    expect(result.undelivered).toBe(0);
  });

  it("is ok with no expected messages", () => {
    expect(judgeRelayStall({ nowSec: NOW, expected: [], lastDeliveredTs: null }).state).toBe("ok");
  });

  it("is pending while the oldest undelivered message is inside the grace period", () => {
    const result = judgeRelayStall({
      nowSec: NOW,
      expected: [{ id: 1, ts: NOW - (RELAY_STALL_GRACE_SEC - 1), deliveredTs: null }],
      lastDeliveredTs: null,
    });
    expect(result.state).toBe("pending");
    expect(result.oldestUndeliveredId).toBe(1);
  });

  it("is stalled once the oldest undelivered message passes the grace period with nothing delivered after it", () => {
    const result = judgeRelayStall({
      nowSec: NOW,
      expected: [
        { id: 2, ts: NOW - 300, deliveredTs: null },
        { id: 1, ts: NOW - 900, deliveredTs: null },
      ],
      lastDeliveredTs: NOW - 5000,
    });
    expect(result).toMatchObject({ state: "stalled", undelivered: 2, oldestUndeliveredId: 1, skippedBeforeDelivery: 0 });
  });

  it("is exactly at the grace boundary pending, one second later stalled", () => {
    const at = (age: number) => judgeRelayStall({
      nowSec: NOW,
      expected: [{ id: 1, ts: NOW - age, deliveredTs: null }],
      lastDeliveredTs: null,
    }).state;
    expect(at(RELAY_STALL_GRACE_SEC)).toBe("pending");
    expect(at(RELAY_STALL_GRACE_SEC + 1)).toBe("stalled");
  });

  it("does not call a gap stalled when a later message was delivered", () => {
    const result = judgeRelayStall({
      nowSec: NOW,
      expected: [
        { id: 1, ts: NOW - 900, deliveredTs: null },
        { id: 2, ts: NOW - 600, deliveredTs: NOW - 599 },
      ],
      lastDeliveredTs: NOW - 599,
    });
    expect(result).toMatchObject({ state: "ok", skippedBeforeDelivery: 1 });
  });

  it("stays stalled for messages after the last delivery even when earlier ones were skipped", () => {
    const result = judgeRelayStall({
      nowSec: NOW,
      expected: [
        { id: 1, ts: NOW - 2000, deliveredTs: null },
        { id: 2, ts: NOW - 1900, deliveredTs: NOW - 1899 },
        { id: 3, ts: NOW - 700, deliveredTs: null },
      ],
      lastDeliveredTs: NOW - 1899,
    });
    expect(result).toMatchObject({ state: "stalled", undelivered: 1, oldestUndeliveredId: 3, skippedBeforeDelivery: 1 });
  });

  it("ignores undelivered messages older than the window (not an ongoing stop)", () => {
    const result = judgeRelayStall({
      nowSec: NOW,
      expected: [{ id: 1, ts: NOW - RELAY_STALL_WINDOW_SEC - 1, deliveredTs: null }],
      lastDeliveredTs: null,
    });
    expect(result.state).toBe("ok");
  });

  it("reproduces the 2026-12-02 incident: many final answers, only the first ever delivered", () => {
    const expected = Array.from({ length: 12 }, (_, i) => ({ id: 100 + i, ts: NOW - 3000 + i * 200, deliveredTs: null }));
    const result = judgeRelayStall({ nowSec: NOW, expected, lastDeliveredTs: NOW - 90_000 });
    expect(result.state).toBe("stalled");
    expect(result.undelivered).toBe(12);
  });
});
