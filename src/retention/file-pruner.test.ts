import { mkdtemp, mkdir, readdir, rm, utimes, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, it } from "vitest";

import { pruneExpiredArchiveFiles } from "./file-pruner.js";

// 実データには触れない。毎回空の一時ディレクトリを作って消す。
let dir: string;
beforeEach(async () => { dir = await mkdtemp(join(tmpdir(), "cc-retention-test-")); });
afterEach(async () => { await rm(dir, { recursive: true, force: true }); });

const day = 24 * 60 * 60 * 1000;
const syncYield = async (): Promise<void> => {};

describe("pruneExpiredArchiveFiles", () => {
  it("deletes expired zips and keeps fresh ones, other files and sub-directories", async () => {
    const now = new Date(2026, 11, 6, 2, 0, 0).getTime();
    await writeFile(join(dir, "transcript_logs-20261001-010000-000.zip"), "old");
    await writeFile(join(dir, "transcript_logs-20261205-010000-000.zip"), "new");
    await writeFile(join(dir, "keep.txt"), "x");
    await mkdir(join(dir, "nested.zip"));
    const untimed = join(dir, "untimed.zip");
    await writeFile(untimed, "x");
    await utimes(untimed, new Date(now - 40 * day), new Date(now - 40 * day));

    const result = await pruneExpiredArchiveFiles({
      dir, kind: "log-archive", cutoffMs: now - 30 * day, yieldEvery: 1, yieldToLoop: syncYield,
    });

    expect(result).toEqual({ scanned: 4, deleted: 2, failed: 0 });
    expect((await readdir(dir)).sort()).toEqual(["keep.txt", "nested.zip", "transcript_logs-20261205-010000-000.zip"]);
  });

  it("does nothing when the directory does not exist yet", async () => {
    await expect(pruneExpiredArchiveFiles({
      dir: join(dir, "missing"), kind: "channel-archive", cutoffMs: Date.now(),
    })).resolves.toEqual({ scanned: 0, deleted: 0, failed: 0 });
  });
});
