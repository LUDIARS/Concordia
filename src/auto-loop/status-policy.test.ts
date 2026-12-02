import { expect, it } from "vitest";
import type { Candidate } from "./policy.js";
import type { LoopTask, TaskPhase } from "./repository.js";
import { classifyAutoLoopTasks, countAutoLoopStatus } from "./status-policy.js";

function candidate(reference: string, overrides: Partial<Candidate> = {}): Candidate {
  return { reference, project: "Cc", title: reference, repoPath: "/cc", priority: null, createdAt: "2026-12-01",
    category: "One,Two,One", status: "pending", ...overrides };
}

function row(reference: string, phase: TaskPhase): LoopTask {
  return { reference, phase, category: "Historic", project: "Cc", version: "v1", title: reference, detail: "",
    runId: null, questionId: null, attempt: 1, clarification: null };
}

it("counts each reference once overall and per group, omitting closed and ineligible work", () => {
  const tracked = [
    row("work", "pr_submitted"), row("reply", "approval"), row("unclear", "unclear"),
    row("implemented", "implemented"), row("closed", "implemented"), row("failure", "failed"),
    row("complete", "completed"), row("declined", "declined"),
  ];
  const tasks = [
    candidate("wait", { project: "Ai" }), candidate("work"), candidate("reply"), candidate("implemented"),
    candidate("closed", { status: "done" }), candidate("complete"), candidate("declined"),
    candidate("assigned", { assigned: true }), candidate("off", { category: "Other" }),
  ];
  const items = classifyAutoLoopTasks(tasks, tracked, new Set(), new Set(["One"]));
  const counts = countAutoLoopStatus([...items, items[0]!]);
  expect(counts.total).toEqual({ waiting: 2, processing: 1, humanReply: 1, implementedReview: 1, failed: 1, timedOut: 0 });
  expect(counts.projects.get("Ai")?.waiting).toBe(1);
  expect(counts.projects.get("Cc")?.processing).toBe(1);
  expect(counts.categories.get("One")).toEqual(counts.categories.get("Two"));
  expect(counts.categories.get("Historic")).toMatchObject({ humanReply: 1, failed: 1 });
});

it("counts every pending unassigned task as waiting while stampede is ON", () => {
  const tasks = [candidate("cc", { category: null }), candidate("ai", { project: "Ai", category: null }),
    candidate("assigned", { assigned: true })];
  const off = countAutoLoopStatus(classifyAutoLoopTasks(tasks, [], new Set(), new Set()));
  const on = countAutoLoopStatus(classifyAutoLoopTasks(tasks, [], new Set(), new Set(), true));
  expect(off.total.waiting).toBe(0);
  expect(on.total.waiting).toBe(2);
});

it("retains the slot while stopping and displays the cutoff separately from failures", () => {
  const items = classifyAutoLoopTasks([candidate("timed-out")], [
    row("stopping", "stopping"), row("timed-out", "timed_out"), row("decision", "preconfirm"),
  ], new Set(), new Set(), false);
  expect(countAutoLoopStatus(items).total).toEqual({
    waiting: 0, processing: 1, humanReply: 1, implementedReview: 0, failed: 0, timedOut: 1,
  });
});
