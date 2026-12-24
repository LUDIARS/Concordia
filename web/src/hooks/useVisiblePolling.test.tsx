// @vitest-environment jsdom
import { act, cleanup, renderHook } from "@testing-library/react";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { isCancelled, useVisiblePolling } from "./useVisiblePolling.js";

let visibility: DocumentVisibilityState = "visible";
const show = (next: DocumentVisibilityState) => act(async () => {
  visibility = next;
  document.dispatchEvent(new Event("visibilitychange"));
});

beforeEach(() => {
  vi.useFakeTimers();
  visibility = "visible";
  vi.spyOn(document, "visibilityState", "get").mockImplementation(() => visibility);
});
afterEach(() => {
  cleanup();
  vi.useRealTimers();
  vi.restoreAllMocks();
});
const pass = (ms: number) => act(async () => { await vi.advanceTimersByTimeAsync(ms); });

describe("見えている間だけの読み直し", () => {
  it("返した間隔で読み、隠れると止まり、また見えるとすぐ読む", async () => {
    const load = vi.fn(async () => 1_500);
    renderHook(() => useVisiblePolling(load));
    await pass(0);
    expect(load).toHaveBeenCalledTimes(1);
    await pass(3_000);
    expect(load).toHaveBeenCalledTimes(3);
    await show("hidden");
    await pass(60_000);
    expect(load).toHaveBeenCalledTimes(3);
    await show("visible");
    expect(load).toHaveBeenCalledTimes(4);
  });

  it("隠れた・離れたときは、途中の読みも中断する", async () => {
    const signals: AbortSignal[] = [];
    const load = vi.fn((signal: AbortSignal) => { signals.push(signal); return new Promise<number>(() => undefined); });
    const view = renderHook(() => useVisiblePolling(load));
    await show("hidden");
    expect(isCancelled(signals[0]!)).toBe(true);
    await show("visible");
    view.unmount();
    expect(isCancelled(signals[1]!)).toBe(true);
    await pass(60_000);
    expect(load).toHaveBeenCalledTimes(2);
  });

  it("前の読みが終わるまで次を読まず、返事が無ければ時間切れにする", async () => {
    let timedOut = false;
    const load = vi.fn((signal: AbortSignal) => new Promise<number>((resolve) => {
      signal.addEventListener("abort", () => { timedOut = !isCancelled(signal); resolve(1_000); });
    }));
    renderHook(() => useVisiblePolling(load));
    await pass(19_000);
    expect(load).toHaveBeenCalledTimes(1);
    await pass(2_000);
    expect(timedOut).toBe(true);
    expect(load).toHaveBeenCalledTimes(2);
  });

  it("null なら止まり、reload で読み直す", async () => {
    const load = vi.fn(async () => null);
    const view = renderHook(() => useVisiblePolling(load));
    await pass(60_000);
    expect(load).toHaveBeenCalledTimes(1);
    await act(async () => view.result.current());
    expect(load).toHaveBeenCalledTimes(2);
  });
});
