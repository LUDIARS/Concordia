import { testDbPort } from "../../tests/helpers/db.js";
import Database from "better-sqlite3";
import { afterEach, describe, expect, it, vi } from "vitest";
import { actioTaskRevision } from "../taskflow/actio-task-revision.js";
import { AutoLoopRepository } from "./repository.js";
import { AutoLoopTick, type TaskForInspection } from "./tick.js";
import type { Candidate, Inspection } from "./policy.js";
import { StampedeConfirmation } from "./stampede-confirmation.js";
import { createStampedePreflightInspector } from "./stampede-preflight-inspection.js";

const NOW = Date.parse("2026-12-01T17:00:00Z");
const dbs: Database.Database[] = [];
afterEach(() => { for (const db of dbs.splice(0)) db.close(); });

function task(reference: string, fields: Partial<TaskForInspection> = {}): TaskForInspection {
  return { reference, project: "Cc", title: reference, repoPath: "/cc", priority: "medium",
    createdAt: "2026-12-01T00:00:00Z", status: "pending", body: "requirements", assigned: false, ...fields };
}

async function fixture(tasks: TaskForInspection[], verdicts: Record<string, Inspection> = {}) {
  const db = new Database(":memory:");
  dbs.push(db);
  const repository = new AutoLoopRepository(testDbPort(db));
  await repository.setEnabled("Cc", true);
  const runs = new Map<string, "delegated" | "completed" | "failed">();
  const answers = new Map<number, string>();
  const list = vi.fn(async (project: string) => tasks.filter((task) => task.project === project));
  const inspect = vi.fn(async (task: TaskForInspection, _answer?: string): Promise<Inspection> =>
    verdicts[task.reference] ?? { kind: "ready", heavy: false, reason: "scoped" });
  const invoke = vi.fn(async (_task: Candidate, runId: string, _answer?: string) => {
    runs.set(runId, "delegated");
    return { ok: true };
  });
  let questionId = 0;
  const createQuestion = vi.fn(async () => ++questionId);
  const capacity = { limit: 3, globalLimit: 4, globalUsed: 0 };
  const warn = vi.fn();
  const read = async (candidate: Candidate) => tasks.find((task) => task.reference === candidate.reference)!;
  const preflight = vi.fn(async (_task: TaskForInspection): Promise<string | null> => null);
  const appendNote = vi.fn(async (candidate: Pick<Candidate, "reference">, note: string) => {
    const item = await read(candidate as Candidate);
    item.body += `\n\n${note}\n`;
    return actioTaskRevision(item.title, item.body, item.priority);
  });
  const confirmation = new StampedeConfirmation({
    repository, read, inspect: preflight, createQuestion, appendNote,
    decision: async row => answers.has(row.questionId!) ? { text: answers.get(row.questionId!)!, at: NOW } : null,
    now: () => NOW, warn,
  });
  const makeTick = () => new AutoLoopTick({
    repository, list, linkedProjects: async () => ["Cc", "Ai"], read, confirmation,
    cutoff: { reconcile: async () => undefined },
    inspect, invoke, createQuestion, answer: async (row) => answers.get(row.questionId!) ?? null,
    runOutcome: (id) => runs.has(id) ? { phase: runs.get(id)!, detail: id } : null,
    capacity: () => ({ ...capacity, globalUsed: capacity.globalUsed + [...runs.values()].filter((phase) => phase === "delegated").length }),
    now: () => NOW, warn,
  });
  return { db, repository, list, inspect, invoke, createQuestion, answers, runs, capacity, makeTick, warn, preflight, appendNote };
}

describe("Actio auto-loop", () => {
  it.each([false, true])("leaves verification tasks to humans (stampede=%s)", async stampede => {
    const review = task("review", { title: "[確認] Concordia #42" });
    const renamed = task("renamed", { title: "[確認] Concordia #43" });
    const work = task("work");
    const f = await fixture([review, renamed, work]);
    await f.repository.setStampede(stampede);
    f.list.mockResolvedValueOnce([review, { ...renamed, title: "Previous title" }, work]);
    await f.makeTick().run(() => true);
    expect(f.preflight.mock.calls.map(([item]) => item.reference)).toEqual(stampede ? ["work"] : []);
    expect(f.inspect.mock.calls.map(([item]) => item.reference)).toEqual(["work"]);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["work"]);
    expect(f.createQuestion).not.toHaveBeenCalled();
  });

  it("distinguishes a human decision from ordinary ambiguity and refuses an undecodable verdict", async () => {
    const judge = vi.fn(async (_prompt: string) => '{"kind":"ready"}');
    const inspect = createStampedePreflightInspector(judge);
    await expect(inspect(task("small-ambiguity"))).resolves.toBeNull();
    expect(judge.mock.calls[0]?.[0]).toContain("実装の細部や通常の要件の曖昧さ");
    judge.mockResolvedValueOnce('{"kind":"confirm","question":"データ移行の時期を決めてください。"}');
    await expect(inspect(task("migration"))).resolves.toBe("データ移行の時期を決めてください。");
    judge.mockResolvedValueOnce('{"kind":"unclear"}');
    await expect(inspect(task("uncertain"))).rejects.toThrow();
  });
  it("scans only enabled projects and fills three slots in priority FIFO order", async () => {
    const f = await fixture([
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
    const f = await fixture([task("a"), task("b"), task("c")]);
    f.capacity.globalUsed = 3;
    await f.makeTick().run(() => true);
    expect(f.invoke).toHaveBeenCalledTimes(1);
  });

  it("uses project OR a case-sensitive Actio label across linked projects", async () => {
    const f = await fixture([
      task("project-only"),
      task("category-only", { project: "Ai", category: "other,\u3000Practice ,Practice" }),
      task("both", { category: "Practice" }),
      task("case-mismatch", { project: "Ai", category: "practice" }),
      task("neither", { project: "Ai" }),
      task("unlinked", { project: "Xx", category: "Practice" }),
    ]);
    await f.repository.setCategoryEnabled("Practice", true);
    await f.makeTick().run(() => true);
    expect(f.list.mock.calls).toEqual([["Cc"], ["Ai"]]);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["both", "category-only", "project-only"]);
  });

  it("uses the current category on read and rechecks the toggle after inspection", async () => {
    const changed = task("changed", { project: "Ai", category: "Label" });
    const disabled = task("disabled", { project: "Ai", category: "Label" });
    const f = await fixture([changed, disabled]);
    await f.repository.setEnabled("Cc", false);
    await f.repository.setCategoryEnabled("Label", true);
    f.list.mockImplementationOnce(async () => []);
    f.list.mockImplementationOnce(async () => [{ ...changed }, disabled]);
    changed.category = "Other";
    f.inspect.mockImplementationOnce(async () => {
      await f.repository.setCategoryEnabled("Label", false);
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
    const f = await fixture([item]);
    await f.repository.setCategoryEnabled("Label", true);
    f.inspect.mockImplementationOnce(async () => {
      item.category = "Other";
      return { kind: "ready", heavy: false, reason: "ready" };
    });
    await f.makeTick().run(() => true);
    expect(f.inspect).toHaveBeenCalledOnce();
    expect(f.invoke).not.toHaveBeenCalled();
  });

  it("dispatches a heavy medium-priority task and keeps clarification and implemented paths", async () => {
    const verdicts: Record<string, Inspection> = {
      "a-heavy": { kind: "ready", heavy: true, reason: "new feature" },
      "b-unclear": { kind: "unclear", question: "which API?" },
      "c-existing": { kind: "implemented", evidence: ["src/feature.ts:12 (abc123)"] },
    };
    const f = await fixture(Object.keys(verdicts).map((id) => task(id)).concat(task("d-ready")), verdicts);
    await f.makeTick().run(() => true);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["a-heavy", "d-ready"]);
    expect(f.createQuestion.mock.calls).toHaveLength(1);
    expect((await f.repository.task("c-existing"))?.detail).toContain("src/feature.ts:12");
    expect((await f.repository.task("a-heavy"))?.phase).toBe("delegated");
    expect((await f.repository.task("b-unclear"))?.phase).toBe("unclear");
    f.answers.set(1, "use API v2");
    verdicts["b-unclear"] = { kind: "ready", heavy: false, reason: "answered" };
    await f.makeTick().run(() => true);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["a-heavy", "d-ready", "b-unclear"]);
    expect(f.invoke.mock.calls.at(-1)?.[2]).toBe("use API v2");
    expect(f.inspect.mock.calls.at(-1)?.[1]).toBe("use API v2");
  });

  it("reserves a legacy approval once when scope, ownership and capacity allow it", async () => {
    const item = task("legacy", { project: "Ai", category: "Label", priority: "low" });
    const f = await fixture([item]);
    const revision = actioTaskRevision(item.title, item.body, item.priority);
    await f.repository.record(item, revision, "approval", "new feature", NOW, 42);
    const tick = f.makeTick();
    await tick.run(() => true);
    await f.repository.setCategoryEnabled("Label", true);
    await tick.run(() => false);
    f.capacity.globalUsed = f.capacity.globalLimit;
    await tick.run(() => true);
    expect((await f.repository.task(item.reference))?.phase).toBe("approval");
    expect(f.invoke).not.toHaveBeenCalled();

    f.capacity.globalUsed = 0;
    await tick.run(() => true);
    expect((await f.repository.task(item.reference))?.phase).toBe("delegated");
    expect(f.inspect).not.toHaveBeenCalled();
    expect(f.createQuestion).not.toHaveBeenCalled();
    expect(f.invoke.mock.calls.at(-1)?.[2]).toBeUndefined();

    f.answers.set(42, "late approval");
    await f.makeTick().run(() => true);
    expect(f.invoke).toHaveBeenCalledOnce();
  });

  it("reinspects a legacy approval after the Actio revision changes", async () => {
    const item = task("changed");
    const f = await fixture([item], { changed: { kind: "unclear", question: "which API?" } });
    await f.repository.record(item, "old-revision", "approval", "new feature", NOW, 42);
    await f.makeTick().run(() => true);
    expect(f.inspect).toHaveBeenCalledWith(item, undefined);
    expect(await f.repository.task(item.reference)).toMatchObject({ phase: "unclear", questionId: 1 });
    expect(await f.repository.ownsQuestion(42)).toBe(false);
    expect(f.invoke).not.toHaveBeenCalled();
  });

  it("stops after OFF during inspection and reconciles accepted work while OFF", async () => {
    const item = task("task");
    const f = await fixture([item]);
    f.inspect.mockImplementationOnce(async () => {
      await f.repository.setEnabled("Cc", false);
      return { kind: "ready", heavy: false, reason: "scoped" };
    });
    await f.makeTick().run(() => true);
    expect(f.invoke).not.toHaveBeenCalled();
    await f.repository.setEnabled("Cc", true);
    await f.makeTick().run(() => true);
    const id = (await f.repository.task("task"))!.runId!;
    await f.repository.setEnabled("Cc", false);
    f.runs.set(id, "completed");
    await f.makeTick().run(() => true);
    expect((await f.repository.task("task"))?.phase).toBe("completed");
    expect(f.invoke).toHaveBeenCalledTimes(1);
  });

  it("stampede dispatches every linked project's pending work newest first into five slots", async () => {
    const f = await fixture([
      task("old-critical", { priority: "critical", createdAt: "2026-11-01T00:00:00Z" }),
      task("ai-newest", { project: "Ai", priority: "low", createdAt: "2026-12-01T09:00:00Z" }),
      task("cc-new", { createdAt: "2026-12-01T08:00:00Z" }),
      task("ai-mid", { project: "Ai", createdAt: "2026-12-01T07:00:00Z" }),
      task("cc-mid", { createdAt: "2026-12-01T06:00:00Z" }),
      task("assigned", { createdAt: "2026-12-01T10:00:00Z", assigned: true }),
      task("undated", { createdAt: "unknown" }),
      task("unlinked", { project: "Xx", createdAt: "2026-12-01T11:00:00Z" }),
    ]);
    await f.repository.setEnabled("Cc", false);
    await f.repository.setStampede(true);
    f.capacity.limit = 5;
    f.capacity.globalLimit = 0;
    await f.makeTick().run(() => true);
    expect(f.list.mock.calls).toEqual([["Cc"], ["Ai"]]);
    expect(f.invoke.mock.calls.map(([item]) => item.reference))
      .toEqual(["ai-newest", "cc-new", "ai-mid", "cc-mid", "old-critical"]);
    expect(await f.repository.tasks("delegated")).toHaveLength(5);
  });

  it("stampede still honors the delegation queue limit and stops new work when turned OFF", async () => {
    const f = await fixture([task("a"), task("b"), task("c")]);
    await f.repository.setEnabled("Cc", false);
    await f.repository.setStampede(true);
    f.capacity.limit = 5;
    f.capacity.globalLimit = 2;
    await f.makeTick().run(() => true);
    expect(f.invoke).toHaveBeenCalledTimes(2);
    await f.repository.setStampede(false);
    f.capacity.globalLimit = 0;
    await f.makeTick().run(() => true);
    expect(f.invoke).toHaveBeenCalledTimes(2);
  });

  it("checks the ordered head at full capacity and resumes only after the Actio decision is confirmed", async () => {
    const risk = task("risk", { createdAt: "2026-12-02T00:00:00Z" });
    const f = await fixture([risk, task("other"), ...Array.from({ length: 5 }, (_, i) => task(`z-${i}`))]);
    await f.repository.setStampede(true);
    f.preflight.mockImplementation(async item => item === risk ? "移行の時期を決めてください。" : null);
    f.capacity.globalUsed = f.capacity.globalLimit;
    await f.makeTick().run(() => true);
    expect(f.preflight.mock.calls.map(([item]) => item.reference)).toEqual(["risk", "other", "z-0", "z-1", "z-2"]);
    expect((await f.repository.task(risk.reference))?.phase).toBe("preconfirm");
    expect(f.invoke).not.toHaveBeenCalled();

    f.answers.set(1, "12 月に移行する");
    f.capacity.globalUsed = 0;
    f.appendNote.mockRejectedValueOnce(new Error("Actio response lost"));
    await f.makeTick().run(() => true);
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).not.toContain("risk");
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toContain("other");
    for (const id of f.runs.keys()) f.runs.set(id, "completed");
    await f.makeTick().run(() => true);
    expect(risk.body).toContain("人間の判断（2026-12-01T17:00:00.000Z / 質問 1）");
    expect(f.invoke.mock.calls.find(([item]) => item === risk)?.[2]).toBe("12 月に移行する");
  });

  it("limits concurrent questions and continues preparing other candidates", async () => {
    const f = await fixture([...Array.from({ length: 6 }, (_, i) => task(`risk-${i}`)), task("z-safe")]);
    await f.repository.setStampede(true);
    f.preflight.mockImplementation(async item => item.reference.startsWith("risk-") ? "判断が必要です。" : null);
    await f.makeTick().run(() => true);
    await f.makeTick().run(() => true);
    expect(f.createQuestion).toHaveBeenCalledTimes(5);
    expect((await f.repository.task("risk-5"))?.phase).toBe("preflight_needed");
    expect(f.invoke.mock.calls.map(([item]) => item.reference)).toEqual(["z-safe"]);
  });

  it("reconciles a persisted reservation against the run ledger and avoids a duplicate invoke", async () => {
    const item = task("task");
    const f = await fixture([item]);
    await f.repository.reserve(item, "v1", "reserved-id", 3, 4, 0);
    f.runs.set("reserved-id", "delegated");
    await f.makeTick().run(() => true);
    expect((await f.repository.task("task"))?.phase).toBe("delegated");
    expect(f.invoke).not.toHaveBeenCalled();
  });
});
