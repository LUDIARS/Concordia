/**
 * 停止スタック見張りの起動と停止 (application)。
 *
 * main は heartbeat を共有メモリへ書き、 自分しか読めないメモリと GC の値を定期的に渡す。
 * 判定・採取・JSONL への追記は worker が行う。
 * 見張りの失敗は本体へ伝播させない。
 *
 * @implements spec/feature/runtime-function-metrics.md — イベントループ停止中のスタック採取
 */
import { isMainThread, Worker } from "node:worker_threads";
import type { RuntimeResourceProbe } from "./runtime-resource-probe.js";
import type { StallStackRecord } from "./stall-stack-policy.js";
import type {
  StallStackMainMessage,
  StallStackWorkerData,
  StallStackWorkerMessage,
} from "./stall-stack-worker.js";

export interface StallStackWatchdogOptions {
  /** heartbeat がこの時間 (ms) 進まなければ停止とみなす。 */
  thresholdMs: number;
  /** 記録を追記する JSONL。 */
  outputPath: string;
  /** 記録の通知。 main が塞がっている間の分は、 停止明けにまとめて届く。 */
  onRecord: (record: StallStackRecord) => void;
  onError?: (error: Error) => void;
  /** 記録に添えるメモリと GC の読み口。 */
  resources?: Pick<RuntimeResourceProbe, "sample" | "collectSince">;
  /** main の値を worker へ渡す間隔 (ms)。 */
  sampleMs?: number;
  beatMs?: number;
  pollMs?: number;
  pendingAfterMs?: number;
}

export interface StallStackWatchdogHandle {
  /** worker が見張りを始めたら解決する。 起動できなければ reject する。 */
  ready: Promise<void>;
  stop: () => void;
}

/** inspector は process の main thread にしか接続できないため、 それ以外では null。 */
export function startStallStackWatchdog(opts: StallStackWatchdogOptions): StallStackWatchdogHandle | null {
  if (!isMainThread) return null;

  const heartbeat = new SharedArrayBuffer(BigInt64Array.BYTES_PER_ELEMENT);
  const beat = new BigInt64Array(heartbeat);
  const writeBeat = (): void => { Atomics.store(beat, 0, BigInt(Date.now())); };
  writeBeat();

  const source = import.meta.url.endsWith(".ts");
  const entry = source ? "./stall-stack-worker.ts" : "./stall-stack-worker.js";
  const workerData: StallStackWorkerData = {
    heartbeat,
    thresholdMs: opts.thresholdMs,
    pollMs: opts.pollMs ?? 250,
    pendingAfterMs: opts.pendingAfterMs ?? 3_000,
    outputPath: opts.outputPath,
  };
  const worker = new Worker(new URL(entry, import.meta.url), {
    workerData,
    ...(source ? { execArgv: ["--import", "tsx"] } : {}),
  });
  const beatTimer = setInterval(writeBeat, opts.beatMs ?? 100);
  beatTimer.unref();

  let stopped = false;
  const report = (error: Error): void => {
    try {
      opts.onError?.(error);
    } catch {
      // 通知先の失敗で見張られる側を落とさない。
    }
  };
  const post = (message: StallStackMainMessage): void => { worker.postMessage(message); };
  let sampleFailing = false;
  const sendSample = (): void => {
    if (!opts.resources) return;
    try {
      post({ type: "sample", sample: opts.resources.sample() });
      sampleFailing = false;
    } catch (error) {
      // 毎回通知するとログが埋まるので、 失敗の始まりだけを知らせる。
      if (!sampleFailing) report(error as Error);
      sampleFailing = true;
    }
  };
  sendSample();
  const sampleTimer = opts.resources ? setInterval(sendSample, opts.sampleMs ?? 1_000) : null;
  sampleTimer?.unref();
  const clearTimers = (): void => {
    clearInterval(beatTimer);
    if (sampleTimer) clearInterval(sampleTimer);
  };
  /** 停止中の記録が main に届くのは停止明けなので、 そこで GC とメモリを集めて追記を頼む。 */
  const recordRecovery = ({ stalledSinceAt }: StallStackRecord): void => {
    const sinceMs = Date.parse(stalledSinceAt);
    opts.resources?.collectSince(sinceMs, (resources) => {
      if (!resources || stopped) return;
      const nowMs = Date.now();
      post({
        type: "recovered",
        record: {
          outcome: "recovered",
          at: new Date(nowMs).toISOString(),
          stalledSinceAt,
          blockedMs: nowMs - sinceMs,
          frames: [],
          resources,
        },
      });
    });
  };
  const ready = new Promise<void>((resolve, reject) => {
    worker.on("message", (message: StallStackWorkerMessage) => {
      if (message.type === "ready") return resolve();
      if (message.type === "failure") return report(new Error(message.error));
      try {
        opts.onRecord(message.record);
      } catch (error) {
        report(error as Error);
      }
      const { outcome } = message.record;
      if (outcome !== "captured" && outcome !== "error") return;
      try {
        recordRecovery(message.record);
      } catch (error) {
        report(error as Error);
      }
    });
    worker.on("error", (error) => {
      reject(error);
      report(error as Error);
    });
    worker.on("exit", (code) => {
      clearTimers();
      const error = new Error(`stall stack worker exited (code ${code})`);
      reject(error);
      if (!stopped) report(error);
    });
  });
  // ready を待たない呼び出し元で unhandled rejection にしない (失敗は onError にも届く)。
  ready.catch(() => {});
  // listener の登録で ref が戻るので、 登録の後に unref する。
  worker.unref();

  return {
    ready,
    stop: () => {
      if (stopped) return;
      stopped = true;
      clearTimers();
      post({ type: "stop" });
    },
  };
}
