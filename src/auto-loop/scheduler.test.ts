import { expect, it, vi } from "vitest";
import { startAutoLoopScheduler } from "./scheduler.js";

it("stops new acquisitions and waits for the in-flight reconciliation", async () => {
  let finish!: () => void;
  const inFlight = new Promise<void>((resolve) => { finish = resolve; });
  const run = vi.fn((_ownsWork: () => boolean) => inFlight);
  const scheduler = startAutoLoopScheduler({ run }, vi.fn());
  expect(run.mock.calls[0]![0]()).toBe(true);
  let ended = false;
  const stopped = scheduler.stop().then(() => { ended = true; });
  await Promise.resolve();
  expect(ended).toBe(false);
  expect(run.mock.calls[0]![0]()).toBe(false);
  finish();
  await stopped;
  expect(ended).toBe(true);
});
