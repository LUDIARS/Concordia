import { describe, expect, it, vi } from "vitest";

import { DEFAULT_RETENTION_POLICY } from "./policy.js";
import { runRetentionSweep, type RetentionDbStep } from "./retention-sweep.js";

const DAY = 24 * 60 * 60 * 1000;
const NOW = Date.UTC(2026, 11, 6);
const noYield = async () => {};

/** `total` 件を `limit` ずつ消す手順。 */
function countingStep(name: string, total: number, days = (p: typeof DEFAULT_RETENTION_POLICY) => p.humanMessageBodyDays) {
  let left = total;
  const run = vi.fn(async (_cutoff: number, limit: number) => {
    const n = Math.min(left, limit);
    left -= n;
    return n;
  });
  return { name, days, run } satisfies RetentionDbStep;
}

describe("runRetentionSweep", () => {
  it("prunes each configured directory with its own cutoff and skips unset ones", async () => {
    const pruneArchiveFiles = vi.fn(async () => ({ scanned: 2, deleted: 1, failed: 0 }));
    const result = await runRetentionSweep({
      policy: DEFAULT_RETENTION_POLICY,
      nowMs: () => NOW,
      pruneArchiveFiles,
      fileSteps: [
        { name: "log-archive", dir: "/tmp/log", kind: "log-archive", days: () => 23 },
        { name: "channel-archive", dir: null, kind: "channel-archive", days: (p) => p.channelArchiveDays },
      ],
      dbSteps: [],
    });
    expect(pruneArchiveFiles).toHaveBeenCalledTimes(1);
    expect(pruneArchiveFiles).toHaveBeenCalledWith({ dir: "/tmp/log", kind: "log-archive", cutoffMs: NOW - 23 * DAY });
    expect(result.files).toEqual({ "log-archive": { scanned: 2, deleted: 1, failed: 0 } });
  });

  it("repeats each db step in chunks with its own cutoff until it returns 0", async () => {
    const bodies = countingStep("chat-bodies", 5);
    const ids = countingStep("chat-ids", 1, (p) => p.personalMetadataDays);
    const result = await runRetentionSweep({
      policy: DEFAULT_RETENTION_POLICY, nowMs: () => NOW, pruneArchiveFiles: vi.fn(),
      fileSteps: [], dbSteps: [bodies, ids], chunkSize: 2, yieldToLoop: noYield,
    });
    expect(bodies.run).toHaveBeenCalledTimes(4);
    expect(bodies.run).toHaveBeenCalledWith(NOW - 30 * DAY, 2);
    expect(ids.run).toHaveBeenCalledWith(NOW - 180 * DAY, 2);
    expect(result.rows).toEqual({ "chat-bodies": { changed: 5, truncated: false }, "chat-ids": { changed: 1, truncated: false } });
  });

  it("stops a step at the per-step cap and leaves the rest for the next run", async () => {
    const step = countingStep("chat-bodies", 100);
    const result = await runRetentionSweep({
      policy: DEFAULT_RETENTION_POLICY, nowMs: () => NOW, pruneArchiveFiles: vi.fn(),
      fileSteps: [], dbSteps: [step], chunkSize: 10, maxRowsPerStep: 25, yieldToLoop: noYield,
    });
    expect(result.rows["chat-bodies"]).toEqual({ changed: 30, truncated: true });
  });

  it("keeps going after a failing step and reports it", async () => {
    const failing: RetentionDbStep = { name: "broken", days: () => 1, run: async () => { throw new Error("no such table"); } };
    const after = countingStep("after", 1);
    const result = await runRetentionSweep({
      policy: DEFAULT_RETENTION_POLICY, nowMs: () => NOW,
      pruneArchiveFiles: vi.fn(async () => { throw new Error("EACCES"); }),
      fileSteps: [{ name: "log-archive", dir: "/tmp/log", kind: "log-archive", days: () => 1 }],
      dbSteps: [failing, after], yieldToLoop: noYield,
    });
    expect(result.errors).toEqual([
      { step: "log-archive", message: "EACCES" },
      { step: "broken", message: "no such table" },
    ]);
    expect(result.rows.after).toEqual({ changed: 1, truncated: false });
  });
});
