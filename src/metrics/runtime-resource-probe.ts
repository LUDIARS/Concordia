/**
 * main thread のメモリと GC を読む adapter。
 *
 * 常時動くのは GC の通知を上限つきの履歴へ積むことだけで、 メモリは求められた時に読む。
 * 観測の失敗は本体へ伝播させない。
 *
 * @implements spec/feature/runtime-function-metrics.md — 停止記録のメモリと GC
 */
import { freemem, totalmem } from "node:os";
import { performance, PerformanceObserver } from "node:perf_hooks";
import { getHeapStatistics } from "node:v8";
import {
  GcHistory,
  gcKindName,
  toMainReading,
  type GcHistoryLimits,
  type HeapMemory,
  type MainResourceSample,
  type ProcessResources,
  type StallResources,
} from "./stall-resource-policy.js";

/** `PerformanceEntry` のうち使う部分。 */
export interface GcPerformanceEntry {
  /** `performance.timeOrigin` からの経過 (ms)。 */
  startTime: number;
  duration: number;
  detail?: unknown;
}

export interface GcSubscription {
  /** 通知待ちの entry を取り出す。 */
  takeRecords: () => GcPerformanceEntry[];
  disconnect: () => void;
}

export interface RuntimeResourceProbeOptions {
  onError?: (error: Error) => void;
  /** 記録に含める直近の GC の件数。 */
  recentGcCount?: number;
  limits?: GcHistoryLimits;
  /** 以下はテスト用の差し替え口。 */
  subscribeGc?: (onEntries: (entries: GcPerformanceEntry[]) => void) => GcSubscription;
  readMemory?: () => HeapMemory;
  readHeapSizeLimit?: () => number;
  readOs?: () => { freeBytes: number; totalBytes: number };
  now?: () => number;
  monotonicNow?: () => number;
  defer?: (fn: () => void) => void;
}

export interface RuntimeResourceProbe {
  /** 今の値。 */
  sample: () => MainResourceSample;
  /**
   * 停止明けに呼ぶ。 停止中の GC の通知が届くのを 1 巡待ってから、
   * `fromMs` から現在までの記録を作る。 作れなければ null。
   */
  collectSince: (fromMs: number, done: (resources: StallResources | null) => void) => void;
  stop: () => void;
}

/** process 全体の値を読む。 worker thread からも呼べる。 */
export function readProcessResources(): ProcessResources {
  return { rssBytes: process.memoryUsage.rss(), osFreeBytes: freemem(), osTotalBytes: totalmem() };
}

function subscribeNodeGc(onEntries: (entries: GcPerformanceEntry[]) => void): GcSubscription {
  const observer = new PerformanceObserver((list) => onEntries(list.getEntries()));
  observer.observe({ entryTypes: ["gc"] });
  return {
    takeRecords: () => observer.takeRecords(),
    disconnect: () => observer.disconnect(),
  };
}

export function createRuntimeResourceProbe(options: RuntimeResourceProbeOptions = {}): RuntimeResourceProbe {
  const readMemory = options.readMemory ?? (() => process.memoryUsage());
  const readHeapSizeLimit = options.readHeapSizeLimit ?? (() => getHeapStatistics().heap_size_limit);
  const readOs = options.readOs ?? (() => ({ freeBytes: freemem(), totalBytes: totalmem() }));
  const now = options.now ?? Date.now;
  const monotonicNow = options.monotonicNow ?? (() => performance.now());
  const defer = options.defer ?? ((fn) => { setImmediate(fn); });
  const recentGcCount = options.recentGcCount ?? 10;
  const history = new GcHistory(options.limits);

  const report = (error: unknown): void => {
    try {
      options.onError?.(error as Error);
    } catch {
      // 通知先の失敗で観測される側を落とさない。
    }
  };
  const record = (entries: GcPerformanceEntry[]): void => {
    // 時計の補正や PC の suspend でずれないよう、 受け取った時点の差で epoch へ直す。
    const offsetMs = now() - monotonicNow();
    for (const entry of entries) {
      const kind = (entry.detail as { kind?: number } | undefined)?.kind ?? 0;
      history.add({ kind: gcKindName(kind), startMs: offsetMs + entry.startTime, durationMs: entry.duration });
    }
  };

  let subscription: GcSubscription | null = null;
  try {
    subscription = (options.subscribeGc ?? subscribeNodeGc)((entries) => {
      try {
        record(entries);
      } catch (error) {
        report(error);
      }
    });
  } catch (error) {
    // GC を観測できなくてもメモリの記録は残す。
    report(error);
  }

  const sample = (): MainResourceSample => {
    const { rss, heapUsed, heapTotal, external, arrayBuffers } = readMemory();
    return {
      sampledAtMs: now(),
      memory: { rss, heapUsed, heapTotal, external, arrayBuffers },
      heapSizeLimit: readHeapSizeLimit(),
      recentGc: history.latest(recentGcCount),
    };
  };

  return {
    sample,
    collectSince: (fromMs, done) => {
      defer(() => {
        let resources: StallResources | null = null;
        try {
          if (subscription) record(subscription.takeRecords());
          const current = sample();
          const os = readOs();
          resources = {
            rssBytes: current.memory.rss,
            osFreeBytes: os.freeBytes,
            osTotalBytes: os.totalBytes,
            main: toMainReading(current, "main-after-recovery", current.sampledAtMs),
            // GC を観測できていない時に「0 件」を記録して GC を除外させない。
            ...(subscription ? { gcOverlap: history.overlap(fromMs, current.sampledAtMs) } : {}),
          };
        } catch (error) {
          report(error);
        }
        try {
          done(resources);
        } catch (error) {
          report(error);
        }
      });
    },
    stop: () => {
      subscription?.disconnect();
      subscription = null;
    },
  };
}
