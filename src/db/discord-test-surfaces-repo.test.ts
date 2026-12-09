import { testDbPort } from "../../tests/helpers/db.js";
import Database from "better-sqlite3";
import { afterEach, beforeEach, describe, expect, it } from "vitest";
import { applyMigrations } from "./schema.js";
import { makeDiscordTestSurfacesRepo } from "./discord-test-surfaces-repo.js";

describe("DiscordTestSurfacesRepo", () => {
  let db: Database.Database;

  beforeEach(() => {
    db = new Database(":memory:");
    applyMigrations(db);
  });

  afterEach(() => db.close());

  it("persists the PR head/worktree binding and closes it idempotently", async () => {
    const repo = makeDiscordTestSurfacesRepo(testDbPort(db), "hq", () => 123);
    const row = await repo.create({
      repoOrigin: "LUDIARS/Concordia",
      prNumber: 42,
      headSha: "abc123",
      repoRootPath: "E:/Document/Ars/Concordia",
      headBranch: "feat/pr-42",
      worktreePath: "E:/Document/Ars/Concordia-pr42",
      threadId: "thread-42",
      contentHash: "hash-1",
      checkStatus: "queued",
    });

    expect(await repo.listOpen()).toEqual([expect.objectContaining({
      id: row.id,
      head_sha: "abc123",
      repo_root_path: "E:/Document/Ars/Concordia",
      head_branch: "feat/pr-42",
      worktree_path: "E:/Document/Ars/Concordia-pr42",
      content_hash: "hash-1",
    })]);

    await repo.close(row.id, "head-updated");
    await repo.close(row.id, "ignored");
    expect(await repo.listOpen()).toEqual([]);
    expect(db.prepare("SELECT close_reason FROM discord_test_surfaces WHERE id = ?").get(row.id))
      .toEqual({ close_reason: "head-updated" });
  });

  it("updates the content fingerprint in place and records the QA run", async () => {
    const repo = makeDiscordTestSurfacesRepo(testDbPort(db), "hq", () => 123);
    const row = await repo.create({
      repoOrigin: "LUDIARS/Concordia",
      prNumber: 42,
      headSha: "abc123",
      repoRootPath: "E:/Document/Ars/Concordia",
      headBranch: "feat/pr-42",
      worktreePath: null,
      threadId: "thread-42",
      contentHash: "hash-1",
      checkStatus: "queued",
    });

    await repo.updateContent(row.id, { headSha: "def456", contentHash: "hash-2", checkStatus: "test_ok" });
    await repo.setQaRun(row.id, "run-qa-1");
    await repo.setControlsMessageId(row.id, "controls-42");
    await repo.clearControlsMessageId(row.id);

    expect(await repo.listOpen()).toEqual([expect.objectContaining({
      id: row.id,
      head_sha: "def456",
      content_hash: "hash-2",
      qa_run_id: "run-qa-1",
      controls_message_id: null,
      thread_id: "thread-42",
    })]);
  });

  it("persists editable config and terminal run state only through valid transitions", async () => {
    const repo = makeDiscordTestSurfacesRepo(testDbPort(db), "hq", () => 123);
    const row = await repo.create({
      repoOrigin: "LUDIARS/Concordia",
      prNumber: 42,
      headSha: "abc",
      repoRootPath: "E:/Document/Ars/Concordia",
      headBranch: "feat/pr-42",
      worktreePath: null,
      threadId: "thread",
      contentHash: null,
      checkStatus: "queued",
    });
    await repo.updateRunConfig(row.id, { provider: "claude", model: "opus", effort: "high" });
    expect(await repo.markStarting(row.id)).toBe(true);
    expect(await repo.markStarting(row.id)).toBe(false);
    await repo.markTesting(row.id, "session-1", "E:/wt");
    await repo.updateRunConfig(row.id, { provider: "codex", model: "sol", effort: "xhigh" });
    await repo.setLocalPrId(row.id, "local-1");
    await repo.markMerged(row.id);
    expect(await repo.findOpen(row.id)).toEqual(expect.objectContaining({
      provider: "claude", model: "opus", effort: "high", run_state: "merged", session_id: "session-1",
      worktree_path: "E:/wt", local_pr_id: "local-1",
    }));
  });

  it("rolls a failed spawn reservation back without reopening a bound session", async () => {
    const repo = makeDiscordTestSurfacesRepo(testDbPort(db), "hq", () => 123);
    const row = await repo.create({
      repoOrigin: "LUDIARS/Concordia",
      prNumber: 43,
      headSha: "def",
      repoRootPath: "E:/Document/Ars/Concordia",
      headBranch: "feat/pr-43",
      worktreePath: null,
      threadId: "thread-43",
      contentHash: null,
      checkStatus: "test_ok",
    });

    expect(await repo.markStarting(row.id)).toBe(true);
    expect((await repo.findOpen(row.id))?.run_state).toBe("starting");
    await repo.resetStarting(row.id);
    expect((await repo.findOpen(row.id))?.run_state).toBe("candidate");

    expect(await repo.markStarting(row.id)).toBe(true);
    await repo.markTesting(row.id, "session-43");
    await repo.resetStarting(row.id);
    expect(await repo.findOpen(row.id)).toEqual(expect.objectContaining({
      run_state: "testing",
      session_id: "session-43",
    }));
  });

  it("accepts one merge per surface and releases it back to the state it came from", async () => {
    const repo = makeDiscordTestSurfacesRepo(testDbPort(db), "hq", () => 123);
    const row = await repo.create({
      repoOrigin: "LUDIARS/Concordia",
      prNumber: 44,
      headSha: "ghi",
      repoRootPath: "E:/Document/Ars/Concordia",
      headBranch: "feat/pr-44",
      worktreePath: null,
      threadId: "thread-44",
      contentHash: null,
      checkStatus: "test_ok",
    });

    expect(await repo.claimMerge(row.id)).toBe(true);
    expect(await repo.claimMerge(row.id)).toBe(false);
    expect((await repo.findOpen(row.id))?.run_state).toBe("merging");
    await repo.releaseMerge(row.id);
    expect((await repo.findOpen(row.id))?.run_state).toBe("candidate");

    expect(await repo.markStarting(row.id)).toBe(true);
    await repo.markTesting(row.id, "session-44");
    expect(await repo.claimMerge(row.id)).toBe(true);
    await repo.releaseMerge(row.id);
    expect((await repo.findOpen(row.id))?.run_state).toBe("testing");

    expect(await repo.claimMerge(row.id)).toBe(true);
    await repo.markMerged(row.id);
    expect(await repo.claimMerge(row.id)).toBe(false);
    await repo.releaseMerge(row.id);
    expect((await repo.findOpen(row.id))?.run_state).toBe("merged");
  });

  it("does not accept a merge for a surface that is not Test OK", async () => {
    const repo = makeDiscordTestSurfacesRepo(testDbPort(db), "hq", () => 123);
    const row = await repo.create({
      repoOrigin: "LUDIARS/Concordia",
      prNumber: 45,
      headSha: "jkl",
      repoRootPath: "E:/Document/Ars/Concordia",
      headBranch: "feat/pr-45",
      worktreePath: null,
      threadId: "thread-45",
      contentHash: null,
      checkStatus: "failed",
    });

    expect(await repo.claimMerge(row.id)).toBe(false);
    expect((await repo.findOpen(row.id))?.run_state).toBe("candidate");
  });
});
