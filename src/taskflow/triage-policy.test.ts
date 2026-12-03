import { describe, expect, it } from "vitest";
import { cancellationAction, classifyTriageTasks, type TriageTask } from "./triage-policy.js";

const now = Date.parse("2026-12-03T00:00:00Z");
const start = "2026-12-01T00:00:00Z";
function task(id: string, options: Partial<TriageTask> = {}): TriageTask {
  return { id, title: id, body: "内容", team: "team", status: "open", working: false, revision: id,
    source: "concordia.taskflow.v3", createdAt: start, lastChanged: start, prs: [], ...options };
}

describe("Actio morning triage", () => {
  it("classifies deterministically, preserves cross-team work, and links review evidence", () => {
    const rows = classifyTriageTasks([
      task("07", { title: "反復", team: "other" }),
      task("06", { title: "反復" }),
      task("05", { title: "反復" }),
      task("04", { lastChanged: "2026-11-19T00:00:00Z" }),
      task("03", { lastChanged: "2026-11-18T23:59:59Z" }),
      task("02", { title: "[確認] 確認する", prs: ["LUDIARS/Concordia #1"] }),
      task("01", { title: "未達受け入れ条件: C-1" }),
    ], now);
    expect(rows.map(row => row.category)).toEqual(["unmet", "review", "stale", "work", "work", "duplicate", "work"]);
    expect(rows[1]?.reason).toContain("LUDIARS/Concordia #1");
    expect(rows[5]?.keep?.id).toBe("05");
  });

  it("refuses changed, replaced or started targets and missing or changed survivors", () => {
    const target = task("duplicate");
    const keep = task("keep");
    const plan = { task: target, keep, reason: "同一" };
    expect(cancellationAction(plan, target, keep)).toBe("cancel");
    expect(cancellationAction(plan, { ...target, revision: "new" }, keep)).toBe("changed");
    expect(cancellationAction(plan, { ...target, working: true }, keep)).toBe("changed");
    expect(cancellationAction(plan, target, null)).toBe("changed");
    expect(cancellationAction(plan, target, { ...keep, status: "cancelled" })).toBe("changed");
  });
});
