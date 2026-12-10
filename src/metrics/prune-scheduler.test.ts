import { describe, expect, it, vi } from "vitest";
import { createPruneScheduler } from "./prune-scheduler.js";

describe("createPruneScheduler", () => {
  it("runs immediately, then at most once per interval", async () => {
    let now = 1_000;
    const prune = vi.fn(async () => {});
    const run = createPruneScheduler(500, () => now);

    expect(await run(prune)).toBe(true);
    now = 1_499;
    expect(await run(prune)).toBe(false);
    now = 1_500;
    expect(await run(prune)).toBe(true);
    expect(prune).toHaveBeenCalledTimes(2);
  });

  it("retries on the next call when pruning fails", async () => {
    const failure = new Error("database busy");
    const prune = vi.fn<(currentTimeMs: number) => Promise<void>>()
      .mockRejectedValueOnce(failure)
      .mockResolvedValueOnce(undefined);
    const run = createPruneScheduler(500, () => 1_000);

    await expect(run(prune)).rejects.toThrow(failure);
    expect(await run(prune)).toBe(true);
    expect(prune).toHaveBeenCalledTimes(2);
  });

  it.each([0, -1, Number.POSITIVE_INFINITY, Number.NaN])("rejects invalid interval %s", (intervalMs) => {
    expect(() => createPruneScheduler(intervalMs)).toThrow(RangeError);
  });
});
