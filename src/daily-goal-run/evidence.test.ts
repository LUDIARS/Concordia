import { describe, expect, it, vi } from "vitest";
import { createEvidenceAdapter, parseCommitLog, prEvidence, repoEvidenceGitArgs } from "./evidence.js";
import type { DailyGoal } from "./domain.js";

const goal = { id: "g", sessionId: "s1", repoPath: "E:/repo", actioTaskIds: ["t1", "t2"] } as DailyGoal;

describe("evidence collection (CC-DG-INV-03 / CC-DG-INV-08)", () => {
  it("parses commit logs and PR state changes into stable evidence keys", () => {
    expect(parseCommitLog("abc1234\t1700000000\tfeat: x\nnot-a-sha\t1\ty\n")).toEqual([
      { key: "commit:abc1234", kind: "commit", summary: "feat: x", at: 1_700_000_000_000 },
    ]);
    expect(prEvidence([{ repo_origin: "o", number: 3, state: "merged", review_state: "approved", updated_at: 2_000, title: "t" }], 1_000_000).map((i) => i.key))
      .toEqual(["pr:o#3:merged", "pr:o#3:review:approved"]);
    expect(prEvidence([{ repo_origin: "o", number: 3, state: "open", review_state: "none", updated_at: 1, title: "t" }], 5_000)).toEqual([]);
  });

  it("collects commits on the session branch, PRs, Revisor state and Actio statuses read-only", async () => {
    const calls: string[][] = [];
    const port = createEvidenceAdapter({
      session: () => ({ repo_path: "E:/wt", repo_origin: "https://x/o.git", branch: "feat/x" }),
      prsBySession: async () => [{ repo_origin: "o", number: 1, state: "open", review_state: "none", updated_at: 9_999_999_999, title: "t" }],
      revisorByBranch: async () => ({ id: "r1", number: 5, status: "open", checkStatus: "test_ok", title: "t", updatedAt: "2026-10-10T00:00:00Z" }),
      taskStatus: async (_repo, ref) => (ref === "actio:t1" ? { status: "done" } : { status: "pending" }),
      git: async (cwd, args) => { calls.push([cwd, ...args]); return "deadbee\t1700000000\tfix\n"; },
    });
    const snap = await port.collect(goal, 1_000);
    expect(calls).toEqual([["E:/wt", "log", "--since=@1", "--format=%H%x09%ct%x09%s", "-n", "200", "--end-of-options", "feat/x", "--"]]);
    expect(snap.items.map((i) => i.key)).toEqual(["commit:deadbee", "pr:o#1:open", "revisor:r1:open:test_ok", "actio:t1:done"]);
    expect(snap.taskStatuses).toEqual({ t1: "done", t2: "pending" });
    expect(snap.unavailable).toEqual([]);
  });

  it.each(["--output=outside.txt", "-n1", "--all", "feat/../x", "feat//x", "feat/x.lock", "feat/.hidden", "feat/x.", " feat/x", "feat/x ", "   ", ""])("rejects invalid Git branch %j without suppressing other sources", async (branch) => {
    const git = vi.fn(async () => "deadbee\t1700000000\tunexpected\n");
    const revisorByBranch = vi.fn(async () => null);
    const port = createEvidenceAdapter({
      session: () => ({ repo_path: "E:/wt", repo_origin: "https://x/o.git", branch }),
      prsBySession: async () => [{ repo_origin: "o", number: 1, state: "open", review_state: "none", updated_at: 9_999_999_999, title: "t" }],
      revisorByBranch,
      taskStatus: async () => ({ status: "done" }),
      git,
    });
    const snap = await port.collect(goal, 1_000);
    expect(git).not.toHaveBeenCalled();
    expect(snap.unavailable).toEqual(["git"]);
    expect(snap.items.map((item) => item.key)).toEqual(["pr:o#1:open", "actio:t1:done", "actio:t2:done"]);
    expect(snap.taskStatuses).toEqual({ t1: "done", t2: "done" });
    if (branch) expect(revisorByBranch).toHaveBeenCalledWith("https://x/o.git", branch);
    else expect(revisorByBranch).not.toHaveBeenCalled();
  });

  it("collects repo-wide commits, repo PRs and Revisor PRs when no session is bound (2026-10-14 方式)", async () => {
    const calls: string[][] = [];
    const session = vi.fn(() => null);
    const port = createEvidenceAdapter({
      session,
      prsBySession: () => { throw new Error("not used"); },
      repoOrigin: (repoPath) => (repoPath === "E:/repo" ? "o/repo" : null),
      prsByRepo: async (origin) => [{ repo_origin: origin, number: 2, state: "merged", review_state: "none", updated_at: 9_999_999_999, title: "t" }],
      revisorByRepository: async () => [
        { id: "r1", number: 5, status: "merged", checkStatus: "test_ok", title: "new", updatedAt: "2026-10-10T00:00:00Z" },
        { id: "r0", number: 4, status: "merged", checkStatus: "test_ok", title: "old", updatedAt: "1970-01-01T00:00:00Z" },
      ],
      taskStatus: async () => ({ status: "pending" }),
      git: async (cwd, args) => { calls.push([cwd, ...args]); return "deadbee\t1700000000\tfix\n"; },
    });
    const snap = await port.collect({ ...goal, sessionId: undefined } as DailyGoal, 1_000);
    expect(session).not.toHaveBeenCalled();
    expect(calls).toEqual([["E:/repo", ...repoEvidenceGitArgs(1_000)]]);
    expect(repoEvidenceGitArgs(1_000)).toEqual(["log", "--branches", "--since=@1", "--format=%H%x09%ct%x09%s", "-n", "200", "--"]);
    expect(snap.items.map((i) => i.key)).toEqual(["commit:deadbee", "pr:o/repo#2:merged", "revisor:r1:merged:test_ok"]);
    expect(snap.unavailable).toEqual([]);
  });

  it("marks PR sources unavailable when the project repo has no origin", async () => {
    const port = createEvidenceAdapter({
      session: () => null, prsBySession: async () => [], repoOrigin: () => null,
      taskStatus: async () => ({ status: "pending" }), git: async () => "",
    });
    const snap = await port.collect({ ...goal, sessionId: undefined, actioTaskIds: [] } as DailyGoal, 0);
    expect(snap.unavailable).toEqual(["pr_records"]);
  });

  it("reports unreadable sources instead of an empty success", async () => {
    const port = createEvidenceAdapter({
      session: () => ({ repo_path: "E:/wt", repo_origin: null, branch: "feat/x" }),
      prsBySession: () => { throw new Error("db"); },
      taskStatus: async () => { throw new Error("actio down"); },
      git: async () => { throw new Error("git"); },
    });
    const snap = await port.collect(goal, 0);
    expect(snap.unavailable).toEqual(["git", "pr_records", "actio"]);
    expect(snap.taskStatuses).toEqual({ t1: "unknown", t2: "unknown" });
  });
});
