import { describe, expect, it } from "vitest";
import {
  scheduleStartupDelivery,
  STARTUP_DELIVERY_MAX_WAIT_MS,
  STARTUP_DELIVERY_MIN_DELAY_MS,
} from "./startup-delivery.js";

const LICTOR = JSON.stringify({ wrapped_by: "lictor" });

function harness(options: { metadata?: string | null } = {}) {
  const state = { elapsed: 0, connected: false, active: true, sent: [] as string[], warnings: [] as string[] };
  const timers: Array<{ at: number; run: () => void }> = [];
  scheduleStartupDelivery({
    metadata: () => (options.metadata === undefined ? LICTOR : options.metadata),
    isActive: () => state.active,
    hasReceiver: () => state.connected,
    warn: (message) => state.warnings.push(message),
    setTimer: (run, ms) => { timers.push({ at: state.elapsed + ms, run }); },
  }, "child", [
    () => { state.sent.push("policy"); },
    () => Promise.reject(new Error("rules unavailable")),
    () => { state.sent.push("brief"); },
  ]);
  const advance = async (ms: number) => {
    const target = state.elapsed + ms;
    for (let next = timers[0]; next && next.at <= target; next = timers[0]) {
      timers.shift();
      state.elapsed = next.at;
      next.run();
      // 判定は口を await してから次の timer を張るので、 張り終わるのを待ってから次を見る。
      await new Promise((resolve) => setImmediate(resolve));
    }
    state.elapsed = target;
    await new Promise((resolve) => setImmediate(resolve));
  };
  return { state, advance };
}

describe("登録直後の配送", () => {
  it("Lictor の接続が遅れても失わず、 接続後に案内 → 依頼文の順で 1 回だけ送る", async () => {
    const h = harness();
    await h.advance(9_000);
    expect(h.state.sent).toEqual([]);
    h.state.connected = true;
    await h.advance(1_000);
    expect(h.state.sent).toEqual(["policy", "brief"]);
    await h.advance(STARTUP_DELIVERY_MAX_WAIT_MS);
    expect(h.state.sent).toEqual(["policy", "brief"]);
    expect(h.state.warnings).toEqual([expect.stringContaining("rules unavailable")]);
  });

  it("接続済みでも最短の待ちの後に送る", async () => {
    const h = harness();
    h.state.connected = true;
    await h.advance(STARTUP_DELIVERY_MIN_DELAY_MS - 1);
    expect(h.state.sent).toEqual([]);
    await h.advance(1);
    expect(h.state.sent).toEqual(["policy", "brief"]);
  });

  it("Lictor 以外のセッションは受信相手を待たない", async () => {
    const h = harness({ metadata: null });
    await h.advance(STARTUP_DELIVERY_MIN_DELAY_MS);
    expect(h.state.sent).toEqual(["policy", "brief"]);
  });

  it("上限まで接続が無ければ記録して送る", async () => {
    const h = harness();
    await h.advance(STARTUP_DELIVERY_MAX_WAIT_MS - 1_000);
    expect(h.state.sent).toEqual([]);
    await h.advance(2_000);
    expect(h.state.sent).toEqual(["policy", "brief"]);
    expect(h.state.warnings[0]).toContain("without a receiver");
  });

  it("待っている間にセッションが終わったら送らない", async () => {
    const h = harness();
    await h.advance(3_000);
    h.state.active = false;
    h.state.connected = true;
    await h.advance(1_000);
    expect(h.state.sent).toEqual([]);
  });
});
