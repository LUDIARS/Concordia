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

describe("startStallStackWatchdog", () => {
  it("records the stack of the function that blocks the main thread", async () => {
    directory = await mkdtemp(join(tmpdir(), "cc-stall-stack-"));
    const outputPath = join(directory, "nested", "stall-stacks.jsonl");

    // 終了コード 0 で返ることは、 停止後の見張りが process を残さないことも示す。
    const { stdout } = await run(process.execPath, ["--import", "tsx", fixture, outputPath], { timeout: 30_000 });
    const result = JSON.parse(stdout.trim()) as { records: StallStackRecord[]; errors: string[] };

    expect(result.errors).toEqual([]);
    expect(result.records).toHaveLength(1);
    const [record] = result.records;
    expect(record?.outcome).toBe("captured");
    expect(record?.stallEnded).toBe(false);
    expect(record?.blockedMs).toBeGreaterThanOrEqual(300);
    const blocker = record?.frames.find((frame) => frame.fn === "busyBlockForStallTest");
    expect(blocker?.url).toMatch(/stall-stack-watchdog\.fixture\.ts$/);
    const written = (await readFile(outputPath, "utf8")).trim().split("\n").map((line) => JSON.parse(line));
    expect(written).toEqual(result.records);
  }, 40_000);

  it.skipIf(isMainThread)("does not start outside the process main thread", () => {
    expect(startStallStackWatchdog({ thresholdMs: 300, outputPath: "unused.jsonl", onRecord: () => {} }))
      .toBeNull();
  });
});
