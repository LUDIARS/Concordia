/**
 * Muse の試遊結果の中継の組み立て (spec/feature/playtest-review-notify.md — Muse の結果の中継)。 bootstrap から 1 回だけ呼ぶ。
 * 指令ブリッジの subscribe で finished を受け、 起動時に台帳から再開し、 周期で再試行する。
 *
 * @implements spec/feature/playtest-review-notify.md — Muse の結果の中継
 */

import type { DbQueryable } from "../db/port/types.js";
import type { InstructionEventListener } from "../agent-instructions/instruction-events.js";
import { SqliteMusePlaytestRelayStore } from "../db/muse-playtest-relays-repo.js";
import { MusePlaytestRelay, type MuseRelayDeps } from "./muse-relay.js";
import type { RelayView } from "./muse-relay-policy.js";
import { saveVoluptasReview } from "./voluptas-client.js";

export const MUSE_RELAY_TICK_MS = 60_000;

export interface MuseRelayRuntime {
  viewOf: (id: string) => Promise<RelayView | null>;
  /** 周期と購読を止め、 走っている回を待つ。 */
  stop: () => Promise<void>;
}

export function startMusePlaytestRelay(input: Omit<MuseRelayDeps, "store" | "save"> & {
  db: DbQueryable;
  subscribe: (listener: InstructionEventListener) => () => void;
  save?: MuseRelayDeps["save"];
  tickMs?: number;
}): MuseRelayRuntime {
  const relay = new MusePlaytestRelay({
    ...input,
    store: new SqliteMusePlaytestRelayStore(input.db),
    save: input.save ?? ((connection, runId, body) => saveVoluptasReview(connection, runId, body)),
  });
  const warn = (error: unknown) => input.log.warn({ error: error instanceof Error ? error.message : String(error) }, "muse playtest relay tick failed");
  const running = new Set<Promise<void>>();
  const track = (work: Promise<void>): void => {
    const settled: Promise<void> = work.catch(warn).finally(() => running.delete(settled));
    running.add(settled);
  };
  // 前の回 (DB と外部への送信を待つ) が終わっていなければ次の回を飛ばす。
  let ticking: Promise<void> | null = null;
  const tick = (): void => {
    if (ticking) return;
    ticking = relay.tick().catch(warn).finally(() => { ticking = null; });
    track(ticking);
  };
  const unsubscribe = input.subscribe((event) => { track(relay.handle(event)); });
  track(relay.resume());
  const timer = setInterval(tick, input.tickMs ?? MUSE_RELAY_TICK_MS);
  timer.unref?.();
  return {
    viewOf: (id) => relay.view(id),
    stop: async () => {
      clearInterval(timer);
      unsubscribe();
      while (running.size > 0) await Promise.all([...running]);
    },
  };
}
