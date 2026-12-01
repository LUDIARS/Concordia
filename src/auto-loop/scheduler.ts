import type { AutoLoopTick } from "./tick.js";

const TICK_MS = 20_000;

export function startAutoLoopScheduler(tick: Pick<AutoLoopTick, "run">, warn: (error: unknown) => void): { stop(): Promise<void> } {
  let stopped = false;
  let running: Promise<void> | null = null;
  const pulse = () => {
    if (stopped || running) return;
    running = tick.run(() => !stopped).catch(warn).finally(() => { running = null; });
  };
  const timer = setInterval(pulse, TICK_MS);
  timer.unref();
  pulse();
  return {
    async stop() {
      stopped = true;
      clearInterval(timer);
      await running;
    },
  };
}
