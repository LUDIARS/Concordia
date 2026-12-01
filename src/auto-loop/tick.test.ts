import Database from "better-sqlite3";
import { afterEach, describe, expect, it, vi } from "vitest";
import { AutoLoopRepository } from "./repository.js";
import { AutoLoopTick, type TaskForInspection } from "./tick.js";
import type { Candidate, Inspection } from "./policy.js";

const NOW = Date.parse("2026-12-01T17:00:00Z");
const dbs: Database.Database[] = [];
afterEach(() => { for (const db of dbs.splice(0)) db.close(); });

function task(reference: string, fields: Partial<TaskForInspection> = {}): TaskForInspection {
  return { reference, project: "Cc", title: reference, repoPath: "/cc", priority: "medium",
    createdAt: "2026-12-01T00:00:00Z", status: "pending", body: "requirements", assigned: false, ...fields };
}

function fixture(tasks: TaskForInspection[], verdicts: Record<string, Inspection> = {}) {
  const db = new Database(":memory:");
  dbs.push(db);
  const repository = new AutoLoopRepository(db);
  repository.setEnabled("Cc", true);
  const runs = new Map<string, "delegated" | "completed" | "failed">();
  const answers = new Map<number, { text: string; index: number | null }>();
  const list = vi.fn(async (project: string) => tasks.filter((task) => task.project === project));
  const inspect = vi.fn(async (task: TaskForInspection, _answer?: string): Promise<Inspection> =>
    verdicts[task.reference] ?? { kind: "ready", heavy: false, reason: "scoped" });
  const invoke = vi.fn(async (_task: Candidate, runId: string, _answer?: string) => {
    runs.set(runId, "delegated");
    return { ok: true };
  });
  let questionId = 0;
  const createQuestion = vi.fn(() => ++questionId);
  const capacity = { limit: 3, globalLimit: 4, globalUsed: 0 };
  const warn = vi.fn();
  const makeTick = () => new AutoLoopTick({
    repository, list, linkedProjects: async () => ["Cc", "Ai"],
    read: async (candidate) => tasks.find((task) => task.reference === candidate.reference)!,
    inspect, invoke, createQuestion, answer: (row) => answers.get(row.questionId!) ?? null,
    runOutcome: (id) => runs.has(id) ? { phase: runs.get(id)!, detail: id } : null,
    capacity: () => ({ ...capacity, globalUsed: capacity.globalUsed + [...runs.values()].filter((phase) => phase === "delegated").length }),
    now: () => NOW, warn,
  });
  return { db, repository, list, inspect, invoke, createQuestion, answers, runs, capacity, makeTick, warn };
}

describe("Actio auto-loop", () => {
  it("scans only enabled projects and fills three slots in priority FIFO order", async () => {
    const f = fixture([
      task("medium"), task("urgent-later", { priority: "critical", createdAt: "2026-12-01T10:00:00Z" }),
      task("high-first", { priority: "high" }), task("off", { project: "Ai", priority: "critical" }),
      task("done", { status: "done", priority: "high" }), task("low", { priority: "low" }),
    ], { "high-first": { kind: "ready", heavy: true, reason: "new feature" } });
    await f.makeTick().run(() => true);
    expect(f.list.mock.calls).toEqual([["Cc"]]);
    expect(f.invoke.mock.calls.map(([t]) => t.reference)).toEqual(["high-first", "urgent-later", "medium"]);
    expect(f.createQuestion).not.toHaveBeenCalled();
    await f.makeTick().run(() => true);
    expect(f.invoke).toHaveBeenCalledTimes(3);
  });

  it("honors global capacity including already queued work", async () => {
    const f = fixture([task("a"), task("b"), task("c")]);
    f.capacity.globalUsed = 3;
    await f.makeTick().run(() => true);
    expect(f.invoke).toHaveBeenCalledTimes(1);
  });

  it("uses project OR a case-sensitive Actio label across linked projects", async () => {
    const f = fixture([
      task("project-only"),
      task("category-only", { project: "Ai", category: "other,\u3000Practice ,Practice" }),
      task("both", { category: "Practice" }),
      task("case-mismatch", { project: "Ai", category: "practice" }),
      task("neither", { project: "Ai" }),
      task("unlinked", { project: "Xx", category: "Practice" }),
    ]);
    f.repository.setCategoryEnabled("Practice", true);
    await f.makeTick().run(() => true);
    expect(f.list.mock.calls).toEqual([["Cc"], ["Ai"]]);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["both", "category-only", "project-only"]);
  });

  it("uses the current category on read and rechecks the toggle after inspection", async () => {
    const changed = task("changed", { project: "Ai", category: "Label" });
    const disabled = task("disabled", { project: "Ai", category: "Label" });
    const f = fixture([changed, disabled]);
    f.repository.setEnabled("Cc", false);
    f.repository.setCategoryEnabled("Label", true);
    f.list.mockImplementationOnce(async () => []);
    f.list.mockImplementationOnce(async () => [{ ...changed }, disabled]);
    changed.category = "Other";
    f.inspect.mockImplementationOnce(async () => {
      f.repository.setCategoryEnabled("Label", false);
      return { kind: "ready", heavy: false, reason: "ready" };
    });
    await f.makeTick().run(() => true);
    expect(f.inspect.mock.calls.map(([item]) => item.reference)).toEqual(["disabled"]);
    expect(f.invoke).not.toHaveBeenCalled();
    await f.makeTick().run(() => true);
    expect(f.list).toHaveBeenCalledTimes(2);
  });

  it("does not dispatch a category-only task whose label is removed during inspection", async () => {
    const item = task("relabeled", { project: "Ai", category: "Label" });
    const f = fixture([item]);
    f.repository.setCategoryEnabled("Label", true);
    f.inspect.mockImplementationOnce(async () => {
      item.category = "Other";
      return { kind: "ready", heavy: false, reason: "ready" };
    });
    await f.makeTick().run(() => true);
    expect(f.inspect).toHaveBeenCalledOnce();
    expect(f.invoke).not.toHaveBeenCalled();
  });

  it("leaves waiting and implemented tasks out of slots and resumes authorized answers after restart", async () => {
    const verdicts: Record<string, Inspection> = {
      "a-heavy": { kind: "ready", heavy: true, reason: "new feature" },
      "b-unclear": { kind: "unclear", question: "which API?" },
      "c-existing": { kind: "implemented", evidence: ["src/feature.ts:12 (abc123)"] },
    };
    const f = fixture(Object.keys(verdicts).map((id) => task(id)).concat(task("d-ready")), verdicts);
    await f.makeTick().run(() => true);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["d-ready"]);
    expect(f.repository.task("c-existing")?.detail).toContain("src/feature.ts:12");
    expect(f.repository.task("a-heavy")?.phase).toBe("approval");
    expect(f.repository.task("b-unclear")?.phase).toBe("unclear");
    f.answers.set(1, { index: 0, text: "proceed" });
    f.answers.set(2, { index: null, text: "use API v2" });
    verdicts["b-unclear"] = { kind: "ready", heavy: false, reason: "answered" };
    await f.makeTick().run(() => true);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["d-ready", "a-heavy", "b-unclear"]);
    expect(f.invoke.mock.calls.at(-1)?.[2]).toBe("use API v2");
    expect(f.inspect.mock.calls.at(-1)?.[1]).toBe("use API v2");
  });

  it("stops after OFF during inspection and reconciles accepted work while OFF", async () => {
    const item = task("task");
    const f = fixture([item]);
    f.inspect.mockImplementationOnce(async () => {
      f.repository.setEnabled("Cc", false);
      return { kind: "ready", heavy: false, reason: "scoped" };
    });
    await f.makeTick().run(() => true);
    expect(f.invoke).not.toHaveBeenCalled();
    f.repository.setEnabled("Cc", true);
    await f.makeTick().run(() => true);
    const id = f.repository.task("task")!.runId!;
    f.repository.setEnabled("Cc", false);
    f.runs.set(id, "completed");
    await f.makeTick().run(() => true);
    expect(f.repository.task("task")?.phase).toBe("completed");
    expect(f.invoke).toHaveBeenCalledTimes(1);
  });

  it("reconciles a persisted reservation against the run ledger and avoids a duplicate invoke", async () => {
    const item = task("task");
    const f = fixture([item]);
    f.repository.reserve(item, "v1", "reserved-id", 3, 4, 0);
    f.runs.set("reserved-id", "delegated");
    await f.makeTick().run(() => true);
    expect(f.repository.task("task")?.phase).toBe("delegated");
    expect(f.invoke).not.toHaveBeenCalled();
  });
});
