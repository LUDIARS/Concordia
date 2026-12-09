import { describe, expect, it, vi } from "vitest";
import { CostBlockSnapshot } from "./cost-block-snapshot.js";
import type { CostBudgetStatus } from "./usage-tracker.js";

function status(blocked: boolean): CostBudgetStatus {
  return { blocked } as CostBudgetStatus;
}

describe("CostBlockSnapshot", () => {
  it("is not blocked before the first read and follows each refresh", async () => {
    const readStatus = vi.fn<() => Promise<CostBudgetStatus>>()
      .mockResolvedValueOnce(status(true))
      .mockResolvedValueOnce(status(false));
    const snapshot = new CostBlockSnapshot({ readStatus });

    expect(snapshot.isBlocked()).toBe(false);
    expect(snapshot.current()).toBeNull();
    await snapshot.refresh();
    expect(snapshot.isBlocked()).toBe(true);
    await snapshot.refresh();
    expect(snapshot.isBlocked()).toBe(false);
  });

  it("keeps the last value when a refresh fails", async () => {
    const warn = vi.fn();
    const readStatus = vi.fn<() => Promise<CostBudgetStatus>>()
      .mockResolvedValueOnce(status(true))
      .mockRejectedValueOnce(new Error("db closed"));
    const snapshot = new CostBlockSnapshot({ readStatus, log: { warn } });

    await snapshot.refresh();
    expect(await snapshot.refresh()).toMatchObject({ blocked: true });
    expect(snapshot.isBlocked()).toBe(true);
    expect(warn).toHaveBeenCalledWith(expect.stringContaining("db closed"));
  });

  it("shares one read between overlapping refreshes", async () => {
    let release!: (value: CostBudgetStatus) => void;
    const readStatus = vi.fn(() => new Promise<CostBudgetStatus>((resolve) => { release = resolve; }));
    const snapshot = new CostBlockSnapshot({ readStatus });

    const first = snapshot.refresh();
    const second = snapshot.refresh();
    release(status(true));

    expect(await first).toMatchObject({ blocked: true });
    expect(await second).toMatchObject({ blocked: true });
    expect(readStatus).toHaveBeenCalledTimes(1);
  });

  it("refreshes on its interval until stopped", async () => {
    vi.useFakeTimers();
    try {
      const readStatus = vi.fn(async () => status(true));
      const snapshot = new CostBlockSnapshot({ readStatus, intervalMs: 1_000 });
      snapshot.start();
      await vi.advanceTimersByTimeAsync(2_000);
      expect(readStatus).toHaveBeenCalledTimes(2);
      snapshot.stop();
      await vi.advanceTimersByTimeAsync(2_000);
      expect(readStatus).toHaveBeenCalledTimes(2);
    } finally {
      vi.useRealTimers();
    }
  });
});
