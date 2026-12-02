import { describe, expect, it, vi } from "vitest";
import { createRelayStallMonitor } from "./stall-monitor.js";
import type { RelayHealthSnapshot, RelaySessionHealth } from "./stall-snapshot.js";

function session(id: string, state: RelaySessionHealth["state"]): RelaySessionHealth {
  return {
    sessionId: id, channelId: "c-" + id, state, undelivered: state === "ok" ? 0 : 2, oldestUndeliveredId: 1,
    oldestUndeliveredTs: 100, skippedBeforeDelivery: 0, lastDeliveredTs: null, drops: [],
    likelyReasons: state === "stalled" ? ["unknown_no_drop_record"] : [],
  };
}

function snapshot(...sessions: RelaySessionHealth[]): RelayHealthSnapshot {
  return { generatedAt: 1000, graceSec: 180, windowSec: 21600, summary: { ok: 0, pending: 0, stalled: 0 }, sessions, totals: [] };
}

function setup(initial: RelayHealthSnapshot, post = vi.fn(async () => true)) {
  let current = initial;
  const warn = vi.fn();
  const monitor = createRelayStallMonitor({ snapshot: () => current, post, now: () => 1_000_000, log: { warn } });
  return { monitor, post, warn, set: (next: RelayHealthSnapshot) => { current = next; } };
}

describe("relay stall monitor", () => {
  it("posts one notice for all newly stalled sessions", async () => {
    const { monitor, post } = setup(snapshot(session("a", "stalled"), session("b", "stalled"), session("c", "ok")));
    expect(await monitor.tick()).toEqual({ stalled: 2, notified: 2 });
    expect(post).toHaveBeenCalledTimes(1);
    const text = (post.mock.calls[0] as unknown as string[])[0]!;
    expect(text).toContain("(2 件)");
  });

  it("does not post for pending or ok sessions", async () => {
    const { monitor, post } = setup(snapshot(session("a", "pending"), session("b", "ok")));
    expect(await monitor.tick()).toEqual({ stalled: 0, notified: 0 });
    expect(post).not.toHaveBeenCalled();
  });

  it("does not repeat the notice for the same ongoing stop", async () => {
    const { monitor, post } = setup(snapshot(session("a", "stalled")));
    await monitor.tick();
    await monitor.tick();
    expect(post).toHaveBeenCalledTimes(1);
  });

  it("notifies a new stop after the session recovered", async () => {
    const { monitor, post, set } = setup(snapshot(session("a", "stalled")));
    await monitor.tick();
    set(snapshot(session("a", "ok")));
    await monitor.tick();
    set(snapshot(session("a", "stalled")));
    await monitor.tick();
    expect(post).toHaveBeenCalledTimes(2);
  });

  it("retries a failed post on the next tick and warns, up to the limit", async () => {
    const post = vi.fn(async () => false);
    const { monitor, warn } = setup(snapshot(session("a", "stalled")), post);
    for (let i = 0; i < 5; i += 1) await monitor.tick();
    expect(post).toHaveBeenCalledTimes(3);
    expect(warn).toHaveBeenCalled();
  });

  it("treats a throwing post as a failed post", async () => {
    const post = vi.fn(async () => { throw new Error("down"); });
    const { monitor, warn } = setup(snapshot(session("a", "stalled")), post);
    expect(await monitor.tick()).toEqual({ stalled: 1, notified: 0 });
    expect(warn.mock.calls.some((call) => String(call[0]).includes("down"))).toBe(true);
  });
});
