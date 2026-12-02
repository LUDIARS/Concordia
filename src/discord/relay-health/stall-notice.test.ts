import { describe, expect, it } from "vitest";
import { createStallNoticeLedger, formatStallNotice, STALL_NOTICE_MAX_ATTEMPTS, STALL_NOTICE_MAX_LINES } from "./stall-notice.js";
import type { RelaySessionHealth } from "./stall-snapshot.js";

function health(over: Partial<RelaySessionHealth> = {}): RelaySessionHealth {
  return {
    sessionId: "lictor-0d421f88-c4f3-40f2-9c59-62fad3e9f144", channelId: "123", state: "stalled", undelivered: 3,
    oldestUndeliveredId: 1, oldestUndeliveredTs: 1000, skippedBeforeDelivery: 0, lastDeliveredTs: null, drops: [],
    likelyReasons: ["no_webhook"], ...over,
  };
}

describe("formatStallNotice", () => {
  it("shows the short id, count, minutes and reason category, and no message body", () => {
    const text = formatStallNotice([health()], 1000 + 600);
    expect(text).toContain("<#123>");
    expect(text).toContain("0d421f88");
    expect(text).toContain("未配達 3 件");
    expect(text).toContain("最古は 10 分前");
    expect(text).toContain("理由の分類: no_webhook");
    expect(text).toContain("GET /v1/discord/relay-health");
  });

  it("caps the lines and reports the rest as a count", () => {
    const many = Array.from({ length: STALL_NOTICE_MAX_LINES + 3 }, (_, i) => health({ sessionId: `lictor-${String(i).padStart(8, "0")}-x` }));
    const text = formatStallNotice(many, 2000);
    expect(text.split("\n").filter((line) => line.startsWith("- <#"))).toHaveLength(STALL_NOTICE_MAX_LINES);
    expect(text).toContain("ほか 3 件");
  });
});

describe("stall notice ledger", () => {
  it("selects a stalled session once and not again while it stays stalled", () => {
    const ledger = createStallNoticeLedger();
    expect(ledger.select(["a"])).toEqual(["a"]);
    ledger.succeeded(["a"]);
    expect(ledger.select(["a"])).toEqual([]);
  });

  it("notifies again after the session stopped being stalled in between", () => {
    const ledger = createStallNoticeLedger();
    ledger.select(["a"]);
    ledger.succeeded(["a"]);
    expect(ledger.select([])).toEqual([]);
    expect(ledger.select(["a"])).toEqual(["a"]);
  });

  it("retries a failed post up to the attempt limit, then stops", () => {
    const ledger = createStallNoticeLedger();
    for (let i = 0; i < STALL_NOTICE_MAX_ATTEMPTS; i += 1) {
      expect(ledger.select(["a"])).toEqual(["a"]);
      ledger.failed(["a"]);
    }
    expect(ledger.select(["a"])).toEqual([]);
  });

  it("only selects sessions that are new while others are already notified", () => {
    const ledger = createStallNoticeLedger();
    ledger.select(["a"]);
    ledger.succeeded(["a"]);
    expect(ledger.select(["a", "b"])).toEqual(["b"]);
  });
});
