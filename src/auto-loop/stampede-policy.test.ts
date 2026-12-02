import { expect, it } from "vitest";
import type { Candidate } from "./policy.js";
import { STAMPEDE_LIMIT, autoLoopLimit, orderStampedeCandidates } from "./stampede-policy.js";

function candidate(reference: string, createdAt: string, overrides: Partial<Candidate> = {}): Candidate {
  return { reference, project: "Cc", title: reference, repoPath: "/cc", priority: null, createdAt, status: "pending", ...overrides };
}

it("uses five slots only while stampede is ON", () => {
  expect(STAMPEDE_LIMIT).toBe(5);
  expect(autoLoopLimit(true, 3)).toBe(5);
  expect(autoLoopLimit(false, 3)).toBe(3);
});

it("orders pending unassigned work newest first, ignoring priority, with unreadable dates last", () => {
  const ordered = orderStampedeCandidates([
    candidate("old-high", "2026-11-01T00:00:00Z", { priority: "high" }),
    candidate("broken", "not a date"),
    candidate("b-same", "2026-12-01T00:00:00Z"),
    candidate("a-same", "2026-12-01T00:00:00Z"),
    candidate("newest", "2026-12-02T00:00:00Z", { priority: "low" }),
    candidate("done", "2026-12-03T00:00:00Z", { status: "done" }),
    candidate("taken", "2026-12-03T00:00:00Z", { assigned: true }),
  ]);
  expect(ordered.map(task => task.reference)).toEqual(["newest", "a-same", "b-same", "old-high", "broken"]);
});
