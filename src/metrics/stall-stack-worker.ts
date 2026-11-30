/**
 * main thread の停止を外から見張り、 停止中の実行スタックを採る worker。
 *
 * main の event loop が塞がると main 側の timer もログも動かないため、 別 thread から
 * heartbeat を読み、 止まっていれば inspector で main を一時停止してスタックを得る。
 * Debugger は採取の間だけ有効にする。
 *
 * @implements spec/feature/runtime-function-metrics.md — イベントループ停止中のスタック採取
 */
import { appendFileSync, mkdirSync } from "node:fs";
import { Session } from "node:inspector";
import { dirname } from "node:path";
import { parentPort, workerData } from "node:worker_threads";
import { readProcessResources } from "./runtime-resource-probe.js";
import { toMainReading, type MainResourceSample } from "./stall-resource-policy.js";
import {
  shouldCaptureStall,
  toStallStackFrames,
  type InspectorCallFrame,
  type StallStackRecord,
} from "./stall-stack-policy.js";

export interface StallStackWorkerData {
  heartbeat: SharedArrayBuffer;
  thresholdMs: number;
  pollMs: number;
  pendingAfterMs: number;
  outputPath: string;
}

export type StallStackWorkerMessage =
  | { type: "ready" }
  | { type: "record"; record: StallStackRecord }
  | { type: "failure"; error: string };

export type StallStackMainMessage =
  | { type: "stop" }
  /** main でしか読めない値の定期サンプル。 停止中の記録はこの直近値で代用する。 */
  | { type: "sample"; sample: MainResourceSample }
  /** 停止明けの記録。 JSONL の書き手を 1 つにするため worker が追記する。 */
  | { type: "recovered"; record: StallStackRecord };

const port = parentPort;
if (!port) throw new Error("stall stack worker must run inside a worker thread");

const { heartbeat, thresholdMs, pollMs, pendingAfterMs, outputPath } = workerData as StallStackWorkerData;
const beat = new BigInt64Array(heartbeat);
const readBeat = (): number => Number(Atomics.load(beat, 0));

const session = new Session();
session.connectToMainThread();

let capturing = false;
let lastCapturedBeatMs = 0;
let latestSample: MainResourceSample | null = null;

function send(message: StallStackWorkerMessage): void {
  port!.postMessage(message);
}

/** process の値は今読み、 main の heap と GC は直近サンプルで代用する。 */
function withResources(record: StallStackRecord): StallStackRecord {
  try {
    return {
      ...record,
      resources: {
        ...readProcessResources(),
        main: latestSample ? toMainReading(latestSample, "main-last-sample", Date.now()) : null,
      },
    };
  } catch (error) {
    send({ type: "failure", error: `stall resource read failed: ${(error as Error).message}` });
    return record;
  }
}

/** main の logger は停止中に使えないので、 worker が直接追記する。 */
function emit(record: StallStackRecord): void {
  try {
    mkdirSync(dirname(outputPath), { recursive: true });
    appendFileSync(outputPath, `${JSON.stringify(record)}\n`, "utf8");
  } catch (error) {
    send({ type: "failure", error: `stall stack write failed: ${(error as Error).message}` });
  }
  send({ type: "record", record });
}

function capture(stalledBeatMs: number): void {
  capturing = true;
  lastCapturedBeatMs = stalledBeatMs;
  const requestedAt = Date.now();
  const blockedMs = (): number => Date.now() - stalledBeatMs;
  const stalledSinceAt = new Date(stalledBeatMs).toISOString();
  const pendingTimer = setTimeout(() => {
    emit(withResources({
      outcome: "pending",
      at: new Date().toISOString(),
      stalledSinceAt,
      blockedMs: blockedMs(),
      frames: [],
    }));
  }, pendingAfterMs);
  let settled = false;
  // `Debugger.enable` は読込済み script を paused より先に通知する。
  const scriptUrls = new Map<string, string>();
  function onScript(message: { params: { scriptId: string; url: string } }): void {
    scriptUrls.set(message.params.scriptId, message.params.url);
  }

  const settle = (record: StallStackRecord): void => {
    if (settled) return;
    settled = true;
    clearTimeout(pendingTimer);
    session.removeListener("Debugger.scriptParsed", onScript);
    session.removeListener("Debugger.paused", onPaused);
    emit(withResources(record));
    session.post("Debugger.disable", () => { capturing = false; });
  };
  const fail = (step: string, error: Error): void => {
    settle({
      outcome: "error",
      at: new Date().toISOString(),
      stalledSinceAt,
      blockedMs: blockedMs(),
      frames: [],
      error: `${step}: ${error.message}`,
    });
  };
  function onPaused(message: { params: { callFrames: InspectorCallFrame[] } }): void {
    // 記録より先に main を再開させる。 frames は通知に含まれていて再開後も使える。
    session.post("Debugger.resume");
    const pausedAt = Date.now();
    settle({
      outcome: "captured",
      at: new Date(pausedAt).toISOString(),
      stalledSinceAt,
      blockedMs: pausedAt - stalledBeatMs,
      pauseDelayMs: pausedAt - requestedAt,
      stallEnded: readBeat() !== stalledBeatMs,
      frames: toStallStackFrames(message.params.callFrames, undefined, scriptUrls),
    });
  }

  session.on("Debugger.scriptParsed", onScript);
  session.once("Debugger.paused", onPaused);
  // enable の応答を待たずに pause を続けて送る。 main がネイティブ処理中だと両方とも
  // JS へ戻るまで処理されないので、 往復を挟むと止めたい関数を抜けてしまう。
  session.post("Debugger.enable", (error) => { if (error) fail("Debugger.enable", error); });
  session.post("Debugger.pause", (error) => { if (error) fail("Debugger.pause", error); });
}

const poll = setInterval(() => {
  const lastBeatMs = readBeat();
  if (!shouldCaptureStall({
    nowMs: Date.now(),
    lastBeatMs,
    thresholdMs,
    lastCapturedBeatMs,
    capturing,
  })) return;
  capture(lastBeatMs);
}, pollMs);

port.on("message", (message: StallStackMainMessage) => {
  if (message?.type === "sample") {
    latestSample = message.sample;
    return;
  }
  if (message?.type === "recovered") return emit(message.record);
  if (message?.type !== "stop") return;
  clearInterval(poll);
  session.disconnect();
  process.exit(0);
});

send({ type: "ready" });
