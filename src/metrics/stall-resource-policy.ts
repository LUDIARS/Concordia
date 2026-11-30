/**
 * 停止の記録に添えるメモリ・GC の整形と区間集計 (純関数と上限つき履歴)。
 *
 * @implements spec/feature/runtime-function-metrics.md — 停止記録のメモリと GC
 */

export interface GcEvent {
  kind: string;
  /** 開始時刻 (epoch ms)。 */
  startMs: number;
  durationMs: number;
}

/** `process.memoryUsage()` の値 (byte)。 */
export interface HeapMemory {
  rss: number;
  heapUsed: number;
  heapTotal: number;
  external: number;
  arrayBuffers: number;
}

/** main thread でしか読めない値の 1 回分。 */
export interface MainResourceSample {
  sampledAtMs: number;
  memory: HeapMemory;
  /** V8 の heap 上限 (byte)。 */
  heapSizeLimit: number;
  /** main が受け取り済みの GC。 古い順。 */
  recentGc: GcEvent[];
}

/** process 全体の値。 どの thread からでも読める (byte)。 */
export interface ProcessResources {
  rssBytes: number;
  osFreeBytes: number;
  osTotalBytes: number;
}

export interface GcOverlap {
  /** 区間に重なった GC の件数。 */
  count: number;
  /** 区間内に収まる部分の合計 (ms)。 */
  totalMs: number;
  /** 区間内に収まる部分が最も長い GC (ms)。 */
  maxMs: number;
  maxKind?: string;
  /** 区間内の GC が履歴の上限で失われた可能性がある。 件数と合計は下限になる。 */
  truncated: boolean;
}

export interface MainResourceReading {
  /**
   * `main-last-sample`: 停止中の記録。 停止前に main が送った値の代用。
   * `main-after-recovery`: 停止明けに main が読んだ値。
   */
  source: "main-last-sample" | "main-after-recovery";
  sampledAt: string;
  ageMs: number;
  memory: HeapMemory;
  heapSizeLimit: number;
  recentGc: Array<{ kind: string; at: string; durationMs: number }>;
}

export interface StallResources extends ProcessResources {
  main: MainResourceReading | null;
  /** 停止明けの記録にだけ付く。 停止中は GC の通知が main に届かない。 */
  gcOverlap?: GcOverlap;
}

/** `PerformanceEntry.detail.kind` (perf_hooks の NODE_PERFORMANCE_GC_*) の名前。 */
export function gcKindName(kind: number): string {
  if (kind === 1) return "minor";
  if (kind === 4) return "major";
  if (kind === 8) return "incremental";
  if (kind === 16) return "weakcb";
  return `unknown(${kind})`;
}

export interface GcHistoryLimits {
  recent?: number;
  long?: number;
  longMs?: number;
}

/**
 * 件数に上限のある GC 履歴。 短い GC が大量に続いても原因になりうる長い GC が押し出されないように、
 * 長いものは別枠にも残す。
 */
export class GcHistory {
  private readonly recent: GcEvent[] = [];
  private readonly long: GcEvent[] = [];
  private readonly recentLimit: number;
  private readonly longLimit: number;
  private readonly longMs: number;
  /** 履歴から完全に失われた GC のうち、 最も遅い終了時刻。 */
  private lostUntilMs = Number.NEGATIVE_INFINITY;

  constructor(limits: GcHistoryLimits = {}) {
    this.recentLimit = limits.recent ?? 512;
    this.longLimit = limits.long ?? 64;
    this.longMs = limits.longMs ?? 100;
  }

  add(event: GcEvent): void {
    this.recent.push(event);
    if (event.durationMs >= this.longMs) {
      this.long.push(event);
      if (this.long.length > this.longLimit) {
        const dropped = this.long.shift()!;
        if (!this.recent.includes(dropped)) this.markLost(dropped);
      }
    }
    if (this.recent.length > this.recentLimit) {
      const dropped = this.recent.shift()!;
      if (!this.long.includes(dropped)) this.markLost(dropped);
    }
  }

  latest(count: number): GcEvent[] {
    return count > 0 ? this.recent.slice(-count) : [];
  }

  overlap(fromMs: number, toMs: number): GcOverlap {
    const result: GcOverlap = { count: 0, totalMs: 0, maxMs: 0, truncated: this.lostUntilMs > fromMs };
    for (const event of new Set([...this.long, ...this.recent])) {
      const inside = Math.min(toMs, event.startMs + event.durationMs) - Math.max(fromMs, event.startMs);
      if (inside <= 0) continue;
      result.count += 1;
      result.totalMs += inside;
      if (inside > result.maxMs) {
        result.maxMs = inside;
        result.maxKind = event.kind;
      }
    }
    result.totalMs = roundMs(result.totalMs);
    result.maxMs = roundMs(result.maxMs);
    return result;
  }

  private markLost(event: GcEvent): void {
    this.lostUntilMs = Math.max(this.lostUntilMs, event.startMs + event.durationMs);
  }
}

function roundMs(value: number): number {
  return Math.round(value * 10) / 10;
}

export function toMainReading(
  sample: MainResourceSample,
  source: MainResourceReading["source"],
  nowMs: number,
): MainResourceReading {
  return {
    source,
    sampledAt: new Date(sample.sampledAtMs).toISOString(),
    ageMs: Math.max(0, nowMs - sample.sampledAtMs),
    memory: sample.memory,
    heapSizeLimit: sample.heapSizeLimit,
    recentGc: sample.recentGc.map((event) => ({
      kind: event.kind,
      at: new Date(event.startMs).toISOString(),
      durationMs: roundMs(event.durationMs),
    })),
  };
}
