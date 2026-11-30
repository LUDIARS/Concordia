import { execFile } from "node:child_process";
import { mkdtemp, readFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";
import { promisify } from "node:util";
import { isMainThread } from "node:worker_threads";
import { afterEach, describe, expect, it } from "vitest";
import type { StallStackRecord } from "./stall-stack-policy.js";
import { startStallStackWatchdog } from "./stall-stack-watchdog.js";

const run = promisify(execFile);
const fixture = fileURLToPath(new URL("./stall-stack-watchdog.fixture.ts", import.meta.url));
let directory: string | null = null;

afterEach(async () => {
  if (directory) await rm(directory, { recursive: true, force: true });
  directory = null;
});

async function runFixture(mode: "busy" | "native") {
  directory = await mkdtemp(join(tmpdir(), "cc-stall-stack-"));
  const outputPath = join(directory, "nested", "stall-stacks.jsonl");

  // 終了コード 0 で返ることは、 停止後の見張りが process を残さないことも示す。
  const { stdout } = await run(
    process.execPath,
    ["--import", "tsx", fixture, outputPath, mode],
    { timeout: 30_000 },
  );
  const result = JSON.parse(stdout.trim()) as { records: StallStackRecord[]; errors: string[] };
  const written = (await readFile(outputPath, "utf8")).trim().split("\n").map((line) => JSON.parse(line));
  return { ...result, written };
}

describe("startStallStackWatchdog", () => {
  it("records the stack of the function that blocks the main thread", async () => {
    const result = await runFixture("busy");

    expect(result.errors).toEqual([]);
    expect(result.records.map((entry) => entry.outcome)).toEqual(["captured", "recovered"]);
    const [record, recovered] = result.records;
    expect(record?.outcome).toBe("captured");
    expect(record?.stallEnded).toBe(false);
    expect(record?.blockedMs).toBeGreaterThanOrEqual(300);
    const blocker = record?.frames.find((frame) => frame.fn === "busyBlockForStallTest");
    expect(blocker?.url).toMatch(/stall-stack-watchdog\.fixture\.ts$/);
    // 停止中の記録は、 main でしか読めない値を停止前のサンプルで代用していると示す。
    expect(record?.resources?.rssBytes).toBeGreaterThan(0);
    expect(record?.resources?.osTotalBytes).toBeGreaterThan(0);
    expect(record?.resources?.main?.source).toBe("main-last-sample");
    expect(record?.resources?.main?.heapSizeLimit).toBeGreaterThan(0);
    expect(record?.resources).not.toHaveProperty("gcOverlap");

    // 停止明けの記録は、 停止中に起きた GC の時間を持つ。
    expect(recovered?.stalledSinceAt).toBe(record?.stalledSinceAt);
    expect(recovered?.resources?.main?.source).toBe("main-after-recovery");
    expect(recovered?.resources?.gcOverlap?.count).toBeGreaterThan(0);
    expect(recovered?.resources?.gcOverlap?.totalMs).toBeGreaterThan(0);
    expect(result.written).toEqual(result.records);
  }, 40_000);

  it("adds the resources to a pending record while the main thread cannot be paused", async () => {
    const result = await runFixture("native");

    expect(result.errors).toEqual([]);
    expect(result.records.map((entry) => entry.outcome)).toEqual(["pending", "captured", "recovered"]);
    expect(result.records[0]?.resources?.main?.source).toBe("main-last-sample");
    expect(result.records[0]?.resources?.rssBytes).toBeGreaterThan(0);
    expect(result.written).toEqual(result.records);
  }, 40_000);

  it.skipIf(isMainThread)("does not start outside the process main thread", () => {
    expect(startStallStackWatchdog({ thresholdMs: 300, outputPath: "unused.jsonl", onRecord: () => {} }))
      .toBeNull();
  });
});
