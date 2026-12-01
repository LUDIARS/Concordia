import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { lstat, mkdir, mkdtemp, readFile, rm, symlink, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { keepWorktreeRecord, type WorktreeRecord } from "./worktree-metadata.js";
import { worktreeGit } from "./worktree-git.js";

describe("ignored worktree metadata", () => {
  let root: string;
  let record: WorktreeRecord;
  beforeEach(async () => {
    root = await mkdtemp(join(tmpdir(), "cc-worktree-metadata-"));
    await worktreeGit(root, ["init", "-b", "main"]);
    record = { version: 1, owner: "a".repeat(64), projectCode: "El", actioProjectId: "El",
      mainRepo: root, worktree: root, branch: "feat/new", baseCommit: "b".repeat(40) };
  // Git initialization can exceed the default hook budget under review load.
  }, 60_000);
  // Windows では git の子プロセスが終わった直後も一時フォルダを掴んでいることがあり (EBUSY)、
  // 負荷の高い審査では 10 秒の既定の上限も超える。 消すのはやり直し、上限を延ばす。
  afterEach(async () => {
    await rm(root, { recursive: true, force: true, maxRetries: 10, retryDelay: 200 });
  }, 60_000);

  it("writes an ignored reference record, retaining the original base on retry", async () => {
    await keepWorktreeRecord(root, "worktree.json", record, worktreeGit);
    const again = await keepWorktreeRecord(root, "worktree.json", { ...record, baseCommit: "c".repeat(40) }, worktreeGit);
    expect(again.baseCommit).toBe(record.baseCommit);
    expect(await worktreeGit(root, ["status", "--porcelain"])).toBe("");
    expect((await worktreeGit(root, ["check-ignore", ".local/concordia/worktree.json"])).trim())
      .toBe(".local/concordia/worktree.json");
    expect(JSON.parse(await readFile(join(root, ".local/concordia/worktree.json"), "utf8"))).toEqual(record);
    expect((await readFile(join(root, ".git/info/exclude"), "utf8")).match(/\/\.local\/concordia\//g)).toHaveLength(1);
    // git を 5 回以上起動する。 負荷の高い審査では既定の 5 秒を超える (2026-10-15 の審査で 10〜14 秒)。
  }, 60_000);

  it("does not overwrite another owner's record or accept task/credential fields", async () => {
    await keepWorktreeRecord(root, "worktree.json", record, worktreeGit);
    await expect(keepWorktreeRecord(root, "worktree.json", { ...record, owner: "c".repeat(64) }, worktreeGit))
      .rejects.toThrow("different request");
    await expect(keepWorktreeRecord(root, "worktree.json", { ...record, token: "secret" } as WorktreeRecord, worktreeGit))
      .rejects.toThrow();
    expect(JSON.parse(await readFile(join(root, ".local/concordia/worktree.json"), "utf8"))).toEqual(record);
    // Like the retry test above, this invokes Git repeatedly; assertions stay unchanged.
  }, 60_000);

  it("refuses a tracked metadata area before modifying Git exclusions", async () => {
    await mkdir(join(root, ".local/concordia"), { recursive: true });
    await writeFile(join(root, ".local/concordia/tracked.json"), "{}");
    await worktreeGit(root, ["add", ".local/concordia/tracked.json"]);
    const before = await readFile(join(root, ".git/info/exclude"), "utf8");
    await expect(keepWorktreeRecord(root, "worktree.json", record, worktreeGit)).rejects.toThrow("must not be tracked");
    expect(await readFile(join(root, ".git/info/exclude"), "utf8")).toBe(before);
    // This test and the next one also invoke Git several times; assertions stay unchanged.
  }, 60_000);

  it("rejects directory junctions and traversal instead of writing through them", async () => {
    const target = join(root, "outside-metadata");
    await mkdir(target);
    await symlink(target, join(root, ".local"), process.platform === "win32" ? "junction" : "dir");
    await expect(keepWorktreeRecord(root, "worktree.json", record, worktreeGit)).rejects.toThrow("not private");
    await expect(lstat(join(target, "concordia"))).rejects.toMatchObject({ code: "ENOENT" });
    await expect(keepWorktreeRecord(root, "../escape.json", record, worktreeGit)).rejects.toThrow("invalid");
    // Exceeded the default 5 s budget under review load (Revisor run, 2026-12-01).
  }, 60_000);
});
