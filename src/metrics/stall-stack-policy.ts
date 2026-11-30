/**
 * event loop 停止中のスタック採取の判定と整形 (純関数)。
 *
 * @implements spec/feature/runtime-function-metrics.md — イベントループ停止中のスタック採取
 */
import type { StallResources } from "./stall-resource-policy.js";

/** inspector の `Debugger.paused` が返す call frame のうち、 記録に使う部分だけ。 */
export interface InspectorCallFrame {
  functionName: string;
  /** Node 24 の V8 は空で返すことがある。 その場合は scriptId から引く。 */
  url: string;
  /** 行・列は 0 始まり。 */
  location: { scriptId?: string; lineNumber: number; columnNumber?: number };
}

export interface StallStackFrame {
  fn: string;
  url: string;
  /** 1 始まり。 */
  line: number;
  /** 1 始まり。 */
  column: number;
}

export interface StallStackRecord {
  /**
   * `pending` は pause がまだ効かない (main が JS へ戻らない) ことを表す途中経過。
   * `recovered` は停止明けに main が足すメモリと GC の記録。
   */
  outcome: "captured" | "pending" | "error" | "recovered";
  /** 記録時刻 (ISO 8601)。 */
  at: string;
  /** 進まなくなった heartbeat の時刻 (ISO 8601)。 同じ停止の記録を束ねる。 */
  stalledSinceAt: string;
  /** 記録時点で最後の heartbeat から経過した時間 (ms)。 */
  blockedMs: number;
  /** pause を依頼してから止まるまでの時間 (ms)。 */
  pauseDelayMs?: number;
  /**
   * pause が効いた時点で heartbeat が進んでいた。 停止明けの別の処理を止めた可能性があり、
   * frames は停止の原因の証拠にならない。
   */
  stallEnded?: boolean;
  frames: StallStackFrame[];
  error?: string;
  /** 読めなければ省く。 */
  resources?: StallResources;
}

export interface StallCaptureState {
  nowMs: number;
  /** main thread が最後に書いた heartbeat (epoch ms)。 0 は未書込。 */
  lastBeatMs: number;
  thresholdMs: number;
  /** 直近に採取を始めた時の heartbeat 値。 */
  lastCapturedBeatMs: number;
  capturing: boolean;
}

/** 1 回の停止 (= 止まった heartbeat 値) につき 1 回だけ採取する。 */
export function shouldCaptureStall(state: StallCaptureState): boolean {
  return !state.capturing
    && state.lastBeatMs > 0
    && state.lastBeatMs !== state.lastCapturedBeatMs
    && state.nowMs - state.lastBeatMs >= state.thresholdMs;
}

/** `file:///E:/x.ts` → `E:/x.ts`、 `file:///srv/x.ts` → `/srv/x.ts`。 他の URL はそのまま。 */
function toFramePath(url: string): string {
  if (!url.startsWith("file://")) return url;
  const path = url.slice("file://".length).replace(/^\/(?=[A-Za-z]:)/, "");
  try {
    return decodeURIComponent(path);
  } catch {
    return path;
  }
}

/**
 * 位置と関数名だけを残す。 scope や変数の値は記録しない。
 * `scriptUrls` は `Debugger.scriptParsed` で集めた scriptId → URL。
 */
export function toStallStackFrames(
  callFrames: readonly InspectorCallFrame[],
  max = 40,
  scriptUrls: ReadonlyMap<string, string> = new Map(),
): StallStackFrame[] {
  return callFrames.slice(0, max).map((frame) => ({
    fn: frame.functionName || "(anonymous)",
    url: toFramePath(frame.url || scriptUrls.get(frame.location.scriptId ?? "") || ""),
    line: frame.location.lineNumber + 1,
    column: (frame.location.columnNumber ?? 0) + 1,
  }));
}

/** 記録 1 件をサービスログ 1 行へ写す。 frame は内側から上限件数まで。 */
export function toStallLogEntry(record: StallStackRecord, maxFrames = 20): {
  message: string;
  fields: Record<string, unknown>;
} {
  const common = {
    outcome: record.outcome,
    stalled_since: record.stalledSinceAt,
    blocked_ms: record.blockedMs,
    resources: record.resources,
  };
  if (record.outcome === "recovered") {
    return { message: "event loop stall resources recorded", fields: common };
  }
  return {
    message: "event loop stall stack captured",
    fields: {
      ...common,
      pause_delay_ms: record.pauseDelayMs,
      stall_ended: record.stallEnded,
      error: record.error,
      frames: record.frames.slice(0, maxFrames),
    },
  };
}
