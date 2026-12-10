import { testDbPort } from "../../tests/helpers/db.js";
import Database from "better-sqlite3";
import { expect, it, vi } from "vitest";
import { AutoLoopRepository } from "./repository.js";
import { StampedeCutoff, type CutoffObservation, type StampedeCutoffPorts } from "./stampede-cutoff.js";
import { stalledReason, STAMPEDE_STALL_MS } from "./stampede-stall-policy.js";

const START = Date.parse("2026-12-03T00:00:00Z");
const TASK = { reference: "actio:one", project: "Cc", title: "作業", repoPath: "/cc",
  status: "pending", priority: null, createdAt: "2026-12-03", category: "Review" };
const observation: CutoffObservation = {
  sessionId: "child-1",
  blocker: { key: "command:one", reason: "コマンド実行", since: START },
  progressAt: START,
  fingerprint: "same",
  summary: "作業 実装\nブランチ feat/one\nworktree /work\nPR 提出記録なし\n未コミット あり",
};

it("requires a supported blocker and 30 minutes since the latest progress", () => {
  const at = START + STAMPEDE_STALL_MS;
  expect(stalledReason(at - 1, START, observation.blocker)).toBeNull();
  expect(stalledReason(at, START + 1, observation.blocker)).toBeNull();
  expect(stalledReason(at, START, null)).toBeNull();
  expect(stalledReason(at, START, observation.blocker)).toBe("コマンド実行");
});

it("holds capacity across uncertain stop and write, then records a terminal cutoff once", async () => {
  const db = new Database(":memory:");
  try {
    const repository = new AutoLoopRepository(testDbPort(db));
    await repository.setStampede(true);
    expect(await repository.reserve(TASK, "v", "run-1", 1, 0, 0)).toBe(true);
    await repository.advance((await repository.task(TASK.reference))!, "delegated", "active", START);
    let now = START;
    let state: Awaited<ReturnType<StampedeCutoffPorts["stopState"]>> = "active";
    let stampede = true;
    const observe = vi.fn(async () => observation);
    const stop = vi.fn(async () => { state = "pending"; throw new Error("stop response lost"); });
    const note = vi.fn(async () => "confirmed");
    note.mockRejectedValueOnce(new Error("PATCH response lost"));
    const cutoff = new StampedeCutoff({
      repository, observe, stopState: async () => state, stop, appendNote: note, now: () => now, warn: vi.fn(),
    });
    const tick = () => cutoff.reconcile(() => true, () => stampede);
    await tick();
    now += STAMPEDE_STALL_MS;
    observe.mockResolvedValue({ ...observation, fingerprint: "worktree changed" });
    await tick();
    expect(stop).not.toHaveBeenCalled();
    now += STAMPEDE_STALL_MS;
    await tick();
    expect((await repository.task(TASK.reference))?.phase).toBe("stopping");
    await tick();
    expect(note).not.toHaveBeenCalled();
    expect(stop).toHaveBeenCalledOnce();
    expect(await repository.reserve({ ...TASK, reference: "actio:two" }, "v", "run-2", 1, 0, 0)).toBe(false);
    state = "stopped";
    stampede = false;
    await tick();
    expect((await repository.task(TASK.reference))?.phase).toBe("stopping");
    await tick();
    expect((await repository.task(TASK.reference))?.phase).toBe("timed_out");
    expect(await repository.report("2026-12-03")).toContainEqual(expect.objectContaining({ phase: "timed_out" }));
    expect(await repository.reserve(TASK, "new-revision", "run-3", 1, 0, 0)).toBe(false);
    expect(await repository.reserve({ ...TASK, reference: "actio:two" }, "v", "run-2", 1, 0, 0)).toBe(true);
    await tick();
    expect(note).toHaveBeenCalledTimes(2);
  } finally { db.close(); }
});
