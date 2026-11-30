import { constants } from "node:perf_hooks";
import { describe, expect, it } from "vitest";
import { GcHistory, gcKindName, toMainReading, type GcEvent } from "./stall-resource-policy.js";

function gc(startMs: number, durationMs: number, kind = "minor"): GcEvent {
  return { kind, startMs, durationMs };
}

describe("gcKindName", () => {
  it("names the kinds reported by perf_hooks", () => {
    expect([
      constants.NODE_PERFORMANCE_GC_MINOR,
      constants.NODE_PERFORMANCE_GC_MAJOR,
      constants.NODE_PERFORMANCE_GC_INCREMENTAL,
      constants.NODE_PERFORMANCE_GC_WEAKCB,
    ].map(gcKindName)).toEqual(["minor", "major", "incremental", "weakcb"]);
    expect(gcKindName(0)).toBe("unknown(0)");
  });
});

describe("GcHistory", () => {
  it("counts only the part of each GC that falls inside the stall", () => {
    const history = new GcHistory();
    history.add(gc(0, 50));
    history.add(gc(90, 30));
    history.add(gc(500, 4_000, "major"));
    history.add(gc(9_990, 100));
    history.add(gc(20_000, 10));

    expect(history.overlap(100, 10_000)).toEqual({
      count: 3,
      totalMs: 20 + 4_000 + 10,
      maxMs: 4_000,
      maxKind: "major",
      truncated: false,
    });
  });

  it("reports no GC for a stall that none overlaps", () => {
    const history = new GcHistory();
    history.add(gc(0, 50));

    expect(history.overlap(100, 200)).toEqual({ count: 0, totalMs: 0, maxMs: 0, truncated: false });
  });

  it("marks totals as truncated when GCs inside the stall were evicted", () => {
    const history = new GcHistory({ recent: 2 });
    for (const start of [100, 200, 300]) history.add(gc(start, 10));

    expect(history.overlap(0, 1_000)).toMatchObject({ count: 2, totalMs: 20, truncated: true });
    // 失われた GC より後の区間は欠けていない。
    expect(history.overlap(150, 1_000)).toMatchObject({ count: 2, truncated: false });
  });

  it("keeps a long GC that many short ones would have pushed out", () => {
    const history = new GcHistory({ recent: 2, longMs: 100 });
    history.add(gc(0, 30_000, "major"));
    for (let i = 0; i < 5; i++) history.add(gc(30_000 + i * 10, 1));

    expect(history.overlap(0, 40_000)).toMatchObject({ maxMs: 30_000, maxKind: "major", truncated: true });
    expect(history.latest(5)).toHaveLength(2);
  });

  it("counts a long GC held in both lists once", () => {
    const history = new GcHistory({ longMs: 100 });
    history.add(gc(0, 500, "major"));

    expect(history.overlap(0, 1_000)).toMatchObject({ count: 1, totalMs: 500 });
  });

  it("bounds the long list as well", () => {
    const history = new GcHistory({ recent: 1, long: 1, longMs: 100 });
    history.add(gc(0, 200));
    history.add(gc(300, 200));
    history.add(gc(600, 1));

    expect(history.overlap(0, 1_000)).toMatchObject({ count: 2, truncated: true });
  });
});

describe("toMainReading", () => {
  it("states the source and age of the sample", () => {
    const memory = { rss: 5, heapUsed: 1, heapTotal: 2, external: 3, arrayBuffers: 4 };

    expect(toMainReading(
      { sampledAtMs: 1_000, memory, heapSizeLimit: 9, recentGc: [gc(500, 1.26)] },
      "main-last-sample",
      1_750,
    )).toEqual({
      source: "main-last-sample",
      sampledAt: new Date(1_000).toISOString(),
      ageMs: 750,
      memory,
      heapSizeLimit: 9,
      recentGc: [{ kind: "minor", at: new Date(500).toISOString(), durationMs: 1.3 }],
    });
  });
});
