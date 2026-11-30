import { constants } from "node:perf_hooks";
import { describe, expect, it } from "vitest";
import {
  createRuntimeResourceProbe,
  readProcessResources,
  type GcPerformanceEntry,
  type RuntimeResourceProbeOptions,
} from "./runtime-resource-probe.js";
import type { StallResources } from "./stall-resource-policy.js";

const memory = { rss: 500, heapUsed: 100, heapTotal: 200, external: 30, arrayBuffers: 4 };

/** 時計・GC 通知・遅延実行を手で動かす。 */
function harness(overrides: Partial<RuntimeResourceProbeOptions> = {}) {
  let notify: (entries: GcPerformanceEntry[]) => void = () => {};
  const waiting: GcPerformanceEntry[] = [];
  const deferred: Array<() => void> = [];
  const errors: string[] = [];
  let disconnected = false;
  const probe = createRuntimeResourceProbe({
    subscribeGc: (onEntries) => {
      notify = onEntries;
      return {
        takeRecords: () => waiting.splice(0),
        disconnect: () => { disconnected = true; },
      };
    },
    readMemory: () => memory,
    readHeapSizeLimit: () => 1_000,
    readOs: () => ({ freeBytes: 7, totalBytes: 70 }),
    // epoch 100_000 の時点で performance clock は 1_000。
    now: () => 100_000,
    monotonicNow: () => 1_000,
    defer: (fn) => { deferred.push(fn); },
    onError: (error) => { errors.push(error.message); },
    ...overrides,
  });
  return {
    probe,
    errors,
    waiting,
    notify: (entry: GcPerformanceEntry) => notify([entry]),
    flush: () => deferred.splice(0).forEach((fn) => fn()),
    get disconnected() { return disconnected; },
  };
}

const major: GcPerformanceEntry = {
  startTime: 200,
  duration: 300,
  detail: { kind: constants.NODE_PERFORMANCE_GC_MAJOR },
};

describe("createRuntimeResourceProbe", () => {
  it("samples memory, heap limit and delivered GCs in epoch time", () => {
    const h = harness();
    h.notify(major);

    expect(h.probe.sample()).toEqual({
      sampledAtMs: 100_000,
      memory,
      heapSizeLimit: 1_000,
      recentGc: [{ kind: "major", startMs: 99_200, durationMs: 300 }],
    });
  });

  it("includes GCs still waiting for delivery after one deferred turn", () => {
    const h = harness();
    const results: Array<StallResources | null> = [];
    h.probe.collectSince(99_000, (resources) => { results.push(resources); });
    expect(results).toEqual([]);

    h.waiting.push(major);
    h.flush();

    expect(results[0]).toMatchObject({
      rssBytes: 500,
      osFreeBytes: 7,
      osTotalBytes: 70,
      main: { source: "main-after-recovery", ageMs: 0, heapSizeLimit: 1_000, memory },
      gcOverlap: { count: 1, totalMs: 300, maxMs: 300, maxKind: "major", truncated: false },
    });
    expect(h.errors).toEqual([]);
  });

  it("omits the GC overlap instead of reporting none when GC cannot be observed", () => {
    const h = harness({ subscribeGc: () => { throw new Error("unsupported"); } });
    const results: Array<StallResources | null> = [];
    h.probe.collectSince(99_000, (resources) => { results.push(resources); });
    h.flush();

    expect(results[0]?.rssBytes).toBe(500);
    expect(results[0]).not.toHaveProperty("gcOverlap");
    expect(h.errors).toEqual(["unsupported"]);
  });

  it("still calls back with null when the values cannot be read", () => {
    const h = harness({ readOs: () => { throw new Error("os failed"); } });
    const results: Array<StallResources | null> = [];
    h.probe.collectSince(99_000, (resources) => { results.push(resources); });
    h.flush();

    expect(results).toEqual([null]);
    expect(h.errors).toEqual(["os failed"]);
  });

  it("does not let a failing callback escape into the deferred turn", () => {
    const h = harness();
    h.probe.collectSince(99_000, () => { throw new Error("log failed"); });

    expect(() => h.flush()).not.toThrow();
    expect(h.errors).toEqual(["log failed"]);
  });

  it("stops observing GC", () => {
    const h = harness();
    h.probe.stop();

    expect(h.disconnected).toBe(true);
  });

  it("reads real process and OS values", () => {
    const values = readProcessResources();

    expect(values.rssBytes).toBeGreaterThan(0);
    expect(values.osTotalBytes).toBeGreaterThanOrEqual(values.osFreeBytes);
  });
});
