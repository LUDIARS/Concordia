/**
 * stall-stack-watchdog.test.ts が子プロセスとして起動する検証用の入口。
 * inspector は process の main thread にしか繋がらないので、 test runner の
 * worker thread 内では確かめられない。
 *
 * 引数: 出力 JSONL のパス、 塞ぎ方 (`busy` は JS の実行、 `native` は一時停止できないネイティブ待ち)。
 * 結果は stdout へ JSON 1 行。
 */
import { execFileSync } from "node:child_process";
import { createRuntimeResourceProbe } from "./runtime-resource-probe.js";
import type { StallStackRecord } from "./stall-stack-policy.js";
import { startStallStackWatchdog } from "./stall-stack-watchdog.js";

let garbage: unknown[] = [];

/** 停止中に GC を起こす。 割り当てだけを続けるループは一時停止が効かないので、 採取の閾値より前に終える。 */
function allocateForStallTest(durationMs: number): void {
  const until = Date.now() + durationMs;
  while (Date.now() < until) {
    garbage = new Array(1_000).fill({ at: until });
  }
}

function busyBlockForStallTest(durationMs: number): void {
  const until = Date.now() + durationMs;
  while (Date.now() < until) {
    // event loop を同期処理で塞ぐ。
  }
}

/** 同期の子プロセス待ちは JS へ戻らないので、 終わるまで一時停止できない。 */
function nativeBlockForStallTest(durationMs: number): void {
  execFileSync(process.execPath, ["-e", `setTimeout(() => {}, ${durationMs})`]);
}

async function run(outputPath: string, mode: string): Promise<void> {
  const records: StallStackRecord[] = [];
  const errors: string[] = [];
  let resolveCaptured: () => void = () => {};
  const captured = new Promise<void>((resolve) => { resolveCaptured = resolve; });
  const resources = createRuntimeResourceProbe({ onError: (error) => { errors.push(error.message); } });
  const watchdog = startStallStackWatchdog({
    thresholdMs: 300,
    pollMs: 50,
    pendingAfterMs: mode === "native" ? 200 : undefined,
    outputPath,
    resources,
    onRecord: (record) => {
      records.push(record);
      if (record.outcome === "recovered" || record.outcome === "error") resolveCaptured();
    },
    onError: (error) => { errors.push(error.message); },
  });
  if (!watchdog) throw new Error("watchdog did not start on the main thread");
  // 見張りは unref されるので、 検証中は process を生かしておく。
  const keepAlive = setInterval(() => {}, 1_000);
  await watchdog.ready;
  if (mode === "native") {
    nativeBlockForStallTest(1_500);
  } else {
    allocateForStallTest(150);
    busyBlockForStallTest(1_500);
  }
  await captured;
  watchdog.stop();
  resources.stop();
  clearInterval(keepAlive);
  process.stdout.write(`${JSON.stringify({ records, errors, allocated: garbage.length })}\n`);
}

const [outputPath, mode = "busy"] = process.argv.slice(2);
if (outputPath) {
  run(outputPath, mode).catch((error: unknown) => {
    process.stderr.write(`${(error as Error).stack ?? String(error)}\n`);
    process.exitCode = 1;
  });
}
