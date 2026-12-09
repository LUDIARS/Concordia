/**
 * 登録直後の配送 (起動時の案内・後継の依頼文) を、 受信相手ができてから送る。
 *
 * Lictor は登録応答の後に自分宛ての WebSocket を開く。 固定の待ち時間で一度だけ流すと、
 * 起動が重いときに受け取る相手がいないまま消える。
 *
 * @implements spec/feature/launch-brief-delivery.md §3
 */

import { decideInjectReceiver } from "./inject-receiver-policy.js";
import type { Awaitable } from "../../shared/awaitable.js";

export const STARTUP_DELIVERY_MIN_DELAY_MS = 1_500;
export const STARTUP_DELIVERY_POLL_MS = 500;
export const STARTUP_DELIVERY_MAX_WAIT_MS = 60_000;

export interface StartupDeliveryPorts {
  metadata(sessionId: string): Awaitable<string | null>;
  isActive(sessionId: string): Awaitable<boolean>;
  /** 未注入なら受信相手を確かめずに最短の待ちで送る。 */
  hasReceiver?: (sessionId: string) => boolean;
  warn(message: string): void;
  setTimer?: (run: () => void, ms: number) => void;
}

/** `deliveries` は渡した順に実行する。 1 件の失敗で後続を止めない。 */
export function scheduleStartupDelivery(
  ports: StartupDeliveryPorts,
  sessionId: string,
  deliveries: ReadonlyArray<() => void | Promise<unknown>>,
): void {
  if (deliveries.length === 0) return;
  const setTimer = ports.setTimer ?? ((run: () => void, ms: number) => { setTimeout(run, ms).unref?.(); });
  let waitedMs = 0;

  const send = async (): Promise<void> => {
    for (const deliver of deliveries) {
      try {
        await deliver();
      } catch (error) {
        ports.warn(`startup delivery skipped session=${sessionId}: ${(error as Error).message}`);
      }
    }
  };

  const attempt = (delayMs: number): void => {
    setTimer(() => {
      waitedMs += delayMs;
      void (async () => {
        try {
          // Shutdown can close the repository before this delayed delivery runs.
          if (!await ports.isActive(sessionId)) return;
          const waiting = ports.hasReceiver !== undefined && decideInjectReceiver({
            metadata: await ports.metadata(sessionId), hasReceiver: ports.hasReceiver(sessionId),
          }) === "not_connected";
          if (waiting && waitedMs < STARTUP_DELIVERY_MAX_WAIT_MS) {
            attempt(STARTUP_DELIVERY_POLL_MS);
            return;
          }
          if (waiting) ports.warn(`startup delivery without a receiver session=${sessionId} waited_ms=${waitedMs}`);
        } catch (error) {
          ports.warn(`startup delivery skipped session=${sessionId}: ${(error as Error).message}`);
          return;
        }
        await send();
      })();
    }, delayMs);
  };

  attempt(STARTUP_DELIVERY_MIN_DELAY_MS);
}
