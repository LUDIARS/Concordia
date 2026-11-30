/**
 * stall-stack-watchdog.test.ts が子プロセスとして起動する検証用の入口。
 * inspector は process の main thread にしか繋がらないので、 test runner の
 * worker thread 内では確かめられない。
 *
 * 引数: 出力 JSONL のパス。 結果は stdout へ JSON 1 行。
 */
import type { StallStackRecord } from "./stall-stack-policy.js";
import { startStallStackWatchdog } from "./stall-stack-watchdog.js";

function busyBlockForStallTest(durationMs: number): void {
  const until = Date.now() + durationMs;
  while (Date.now() < until) {
    // event loop を同期処理で塞ぐ。
  }
}

async function run(outputPath: string): Promise<void> {
  const records: StallStackRecord[] = [];
  const errors: string[] = [];
  let resolveCaptured: () => void = () => {};
  const captured = new Promise<void>((resolve) => { resolveCaptured = resolve; });
  const watchdog = startStallStackWatchdog({
    thresholdMs: 300,
    pollMs: 50,
    outputPath,
    onRecord: (record) => {
      records.push(record);
      if (record.outcome !== "pending") resolveCaptured();
    },
    onError: (error) => { errors.push(error.message); },
  });
  if (!watchdog) throw new Error("watchdog did not start on the main thread");
  // 見張りは unref されるので、 検証中は process を生かしておく。
  const keepAlive = setInterval(() => {}, 1_000);
  await watchdog.ready;
  busyBlockForStallTest(1_500);
  await captured;
  watchdog.stop();
  clearInterval(keepAlive);
  process.stdout.write(`${JSON.stringify({ records, errors })}\n`);
}

const outputPath = process.argv[2];
if (outputPath) {
  run(outputPath).catch((error: unknown) => {
    process.stderr.write(`${(error as Error).stack ?? String(error)}\n`);
    process.exitCode = 1;
  });
}
