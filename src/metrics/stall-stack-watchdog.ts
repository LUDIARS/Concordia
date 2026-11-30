/**
 * 停止スタック見張りの起動と停止 (application)。
 *
 * main は heartbeat を共有メモリへ書くだけで、 判定と採取は worker が行う。
 * 見張りの失敗は本体へ伝播させない。
 *
 * @implements spec/feature/runtime-function-metrics.md — イベントループ停止中のスタック採取
 */
import { isMainThread, Worker } from "node:worker_threads";
import type { StallStackRecord } from "./stall-stack-policy.js";
import type { StallStackWorkerData, StallStackWorkerMessage } from "./stall-stack-worker.js";

export interface StallStackWatchdogOptions {
  /** heartbeat がこの時間 (ms) 進まなければ停止とみなす。 */
  thresholdMs: number;
  /** 記録を追記する JSONL。 */
  outputPath: string;
  /** 記録の通知。 main が塞がっている間の分は、 停止明けにまとめて届く。 */
  onRecord: (record: StallStackRecord) => void;
  onError?: (error: Error) => void;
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
  const ready = new Promise<void>((resolve, reject) => {
    worker.on("message", (message: StallStackWorkerMessage) => {
      if (message.type === "ready") return resolve();
      if (message.type === "failure") return report(new Error(message.error));
      try {
        opts.onRecord(message.record);
      } catch (error) {
        report(error as Error);
      }
    });
    worker.on("error", (error) => {
      reject(error);
      report(error as Error);
    });
    worker.on("exit", (code) => {
      clearInterval(beatTimer);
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
      clearInterval(beatTimer);
      worker.postMessage({ type: "stop" });
    },
  };
}
