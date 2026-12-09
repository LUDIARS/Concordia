import { describe, expect, it, vi } from "vitest";
import { createSessionChannelIdSnapshot } from "./session-channel-ids.js";

describe("session channel id snapshot", () => {
  it("answers from the last refresh and keeps the old ids when a refresh fails", async () => {
    const listChannelIds = vi.fn(async () => ["c1", "c2"]);
    const warn = vi.fn();
    const snapshot = createSessionChannelIdSnapshot({ listChannelIds }, { warn });

    expect(snapshot.has("c1")).toBe(false);
    await snapshot.refresh();
    expect(snapshot.has("c1")).toBe(true);
    expect(snapshot.has("c3")).toBe(false);

    listChannelIds.mockRejectedValueOnce(new Error("db closed"));
    await snapshot.refresh();
    expect(snapshot.has("c2")).toBe(true);
    expect(warn).toHaveBeenCalledWith(expect.stringContaining("db closed"));
  });

  it("joins a refresh that is still running instead of starting another", async () => {
    let release!: (ids: string[]) => void;
    const listChannelIds = vi.fn(() => new Promise<string[]>((resolve) => { release = resolve; }));
    const snapshot = createSessionChannelIdSnapshot({ listChannelIds }, { warn: vi.fn() });

    const first = snapshot.refresh();
    const second = snapshot.refresh();
    expect(listChannelIds).toHaveBeenCalledTimes(1);
    release(["c9"]);
    await Promise.all([first, second]);
    expect(snapshot.has("c9")).toBe(true);

    listChannelIds.mockResolvedValueOnce([]);
    await snapshot.refresh();
    expect(listChannelIds).toHaveBeenCalledTimes(2);
    expect(snapshot.has("c9")).toBe(false);
  });
});
