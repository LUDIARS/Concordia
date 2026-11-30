import { describe, expect, it } from "vitest";
import {
  shouldCaptureStall,
  toStallLogEntry,
  toStallStackFrames,
  type StallCaptureState,
  type StallStackRecord,
} from "./stall-stack-policy.js";

const stalled: StallCaptureState = {
  nowMs: 10_000,
  lastBeatMs: 5_000,
  thresholdMs: 5_000,
  lastCapturedBeatMs: 0,
  capturing: false,
};

describe("shouldCaptureStall", () => {
  it("captures once the heartbeat is older than the threshold", () => {
    expect(shouldCaptureStall(stalled)).toBe(true);
    expect(shouldCaptureStall({ ...stalled, nowMs: 9_999 })).toBe(false);
  });

  it("captures only once for the same stalled heartbeat", () => {
    expect(shouldCaptureStall({ ...stalled, nowMs: 60_000, lastCapturedBeatMs: 5_000 })).toBe(false);
    expect(shouldCaptureStall({ ...stalled, nowMs: 60_000, lastBeatMs: 20_000, lastCapturedBeatMs: 5_000 }))
      .toBe(true);
  });

  it("does not start while a capture is in progress", () => {
    expect(shouldCaptureStall({ ...stalled, capturing: true })).toBe(false);
  });

  it("ignores a heartbeat that has never been written", () => {
    expect(shouldCaptureStall({ ...stalled, lastBeatMs: 0 })).toBe(false);
  });
});

describe("toStallStackFrames", () => {
  const frame = (functionName: string, url: string) => ({
    functionName,
    url,
    location: { lineNumber: 0, columnNumber: 4 },
  });

  it("converts positions to 1-based and names anonymous functions", () => {
    expect(toStallStackFrames([frame("", "node:internal/timers")])).toEqual([
      { fn: "(anonymous)", url: "node:internal/timers", line: 1, column: 5 },
    ]);
  });

  it("turns file URLs into paths on Windows and POSIX", () => {
    const urls = toStallStackFrames([
      frame("a", "file:///E:/Document/Ars/Concordia/dist/server.js"),
      frame("b", "file:///srv/concordia/my%20app/server.js"),
      frame("c", "file:///srv/broken%/server.js"),
    ]).map((entry) => entry.url);
    expect(urls).toEqual([
      "E:/Document/Ars/Concordia/dist/server.js",
      "/srv/concordia/my app/server.js",
      "/srv/broken%/server.js",
    ]);
  });

  it("resolves an empty frame URL from the parsed scripts", () => {
    const callFrames = [
      { functionName: "a", url: "", location: { scriptId: "7", lineNumber: 1 } },
      { functionName: "b", url: "", location: { scriptId: "8", lineNumber: 1 } },
    ];
    const urls = new Map([["7", "file:///E:/app/dist/a.js"]]);
    expect(toStallStackFrames(callFrames, 40, urls).map((entry) => entry.url)).toEqual(["E:/app/dist/a.js", ""]);
  });

  it("keeps only positions and names, bounded to the innermost frames", () => {
    const callFrames = Array.from({ length: 50 }, (_, index) => ({
      ...frame(`f${index}`, ""),
      scopeChain: [{ type: "local" }],
    }));
    const frames = toStallStackFrames(callFrames);
    expect(frames).toHaveLength(40);
    expect(frames[0]?.fn).toBe("f0");
    expect(Object.keys(frames[0] ?? {}).sort()).toEqual(["column", "fn", "line", "url"]);
    expect(toStallStackFrames(callFrames, 2)).toHaveLength(2);
  });
});

describe("toStallLogEntry", () => {
  const resources = { rssBytes: 1, osFreeBytes: 2, osTotalBytes: 3, main: null };
  const record: StallStackRecord = {
    outcome: "captured",
    at: "2026-12-01T00:00:10.000Z",
    stalledSinceAt: "2026-12-01T00:00:00.000Z",
    blockedMs: 10_000,
    frames: Array.from({ length: 30 }, (_, line) => ({ fn: "f", url: "a.js", line, column: 1 })),
    resources,
  };

  it("logs the resources with the captured stack and limits the frames", () => {
    const entry = toStallLogEntry(record);

    expect(entry.message).toBe("event loop stall stack captured");
    expect(entry.fields).toMatchObject({ stalled_since: record.stalledSinceAt, blocked_ms: 10_000, resources });
    expect(entry.fields.frames).toHaveLength(20);
  });

  it("logs the record added after recovery as resources only", () => {
    const entry = toStallLogEntry({ ...record, outcome: "recovered", frames: [] });

    expect(entry.message).toBe("event loop stall resources recorded");
    expect(entry.fields).toMatchObject({ outcome: "recovered", resources });
    expect(entry.fields).not.toHaveProperty("frames");
  });
});
