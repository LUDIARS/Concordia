/**
 * 配達の停止を周期で判定し、 停止になったセッションを報告チャンネルへ 1 通で知らせる。
 *
 * 読み取りと報告の投稿だけを行う。 配達の再送・修復・セッションの停止はしない (CC-RLYH-06)。
 *
 * @implements CC-RLYH-05
 * @implements CC-RLYH-06
 */

import { createStallNoticeLedger, formatStallNotice, type StallNoticeLedger } from "./stall-notice.js";
import type { RelayHealthSnapshot } from "./stall-snapshot.js";
import type { Awaitable } from "../../shared/awaitable.js";

/** 判定の周期。 猶予 (180 秒) より十分短ければよい。 */
export const RELAY_STALL_TICK_MS = 60 * 1000;

export interface RelayStallMonitorPorts {
  snapshot(nowSec: number): Awaitable<RelayHealthSnapshot>;
  /** 報告チャンネルへ投稿する。 投稿できたかを返す。 */
  post(text: string): Promise<boolean>;
  now?: () => number;
  log: { warn: (message: string) => void };
  ledger?: StallNoticeLedger;
}

export interface RelayStallMonitor {
  tick(): Promise<{ stalled: number; notified: number }>;
}

export function createRelayStallMonitor(ports: RelayStallMonitorPorts): RelayStallMonitor {
  const ledger = ports.ledger ?? createStallNoticeLedger();
  const now = ports.now ?? (() => Date.now());
  return {
    async tick() {
      const nowSec = Math.floor(now() / 1000);
      const snapshot = await ports.snapshot(nowSec);
      const stalled = snapshot.sessions.filter((session) => session.state === "stalled");
      const targets = new Set(ledger.select(stalled.map((session) => session.sessionId)));
      const toNotify = stalled.filter((session) => targets.has(session.sessionId));
      if (toNotify.length === 0) return { stalled: stalled.length, notified: 0 };
      const ids = toNotify.map((session) => session.sessionId);
      let posted = false;
      try {
        posted = await ports.post(formatStallNotice(toNotify, nowSec));
      } catch (error) {
        ports.log.warn(`relay-health: stall notice post threw: ${(error as Error).message}`);
      }
      if (posted) {
        ledger.succeeded(ids);
        return { stalled: stalled.length, notified: ids.length };
      }
      ledger.failed(ids);
      ports.log.warn(`relay-health: stall notice not posted sessions=${ids.length}`);
      return { stalled: stalled.length, notified: 0 };
    },
  };
}
