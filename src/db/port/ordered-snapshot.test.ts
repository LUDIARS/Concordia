import { describe, expect, it, vi } from "vitest";
import { orderedRefresh, settledReady, startSnapshotRefresh } from "./ordered-snapshot.js";

function deferred<T>() {
  let resolve!: (value: T) => void;
  const promise = new Promise<T>((r) => { resolve = r; });
  return { promise, resolve };
}

describe("orderedRefresh (spec/design/db-port.md §9)", () => {
  it("keeps the result of the later refresh when an earlier, slower one finishes last", async () => {
    const slow = deferred<string>();
    const fast = deferred<string>();
    const loads = [slow.promise, fast.promise];
    let value = "initial";
    const refresh = orderedRefresh(() => loads.shift()!, (next) => { value = next; });
    const first = refresh();
    const second = refresh();
    fast.resolve("new");
    await second;
    slow.resolve("old");
    await first;
    expect(value).toBe("new");
  });

  it("does not apply a failed load and lets the caller see the failure", async () => {
    let value = "kept";
    const refresh = orderedRefresh(async () => { throw new Error("db closed"); }, (next: string) => { value = next; });
    await expect(refresh()).rejects.toThrow("db closed");
    expect(value).toBe("kept");
  });
});

describe("startSnapshotRefresh", () => {
  it("skips a tick while the previous refresh is running and waits for it when stopped", async () => {
    vi.useFakeTimers();
    try {
      const gate = deferred<void>();
      const refresh = vi.fn(() => gate.promise);
      const stop = startSnapshotRefresh(refresh, 1_000, () => {});
      await vi.advanceTimersByTimeAsync(3_500);
      expect(refresh).toHaveBeenCalledTimes(1);
      let stopped = false;
      const stopping = stop().then(() => { stopped = true; });
      await Promise.resolve();
      expect(stopped).toBe(false);
      gate.resolve();
      await stopping;
      expect(stopped).toBe(true);
    } finally {
      vi.useRealTimers();
    }
  });

  it("reports a failed refresh and keeps the interval running", async () => {
    vi.useFakeTimers();
    try {
      const warn = vi.fn();
      const refresh = vi.fn().mockRejectedValueOnce(new Error("busy")).mockResolvedValue(undefined);
      const stop = startSnapshotRefresh(refresh, 1_000, warn);
      await vi.advanceTimersByTimeAsync(2_500);
      expect(warn).toHaveBeenCalledWith("snapshot refresh failed: busy");
      expect(refresh).toHaveBeenCalledTimes(2);
      await stop();
    } finally {
      vi.useRealTimers();
    }
  });
});

describe("settledReady", () => {
  it("returns the rejection to a waiter without leaving an unhandled rejection", async () => {
    const ready = settledReady(Promise.reject(new Error("not ready")));
    await expect(ready).rejects.toThrow("not ready");
  });
});
