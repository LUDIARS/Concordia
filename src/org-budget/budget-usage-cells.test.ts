import { describe, expect, it } from "vitest";
import { lockOrder, usageCellId, usageCells } from "./budget-usage-cells.js";

const base = { orgTier: "org:anthropic", companyTier: "company:sub1", dayKey: "2026-12-09", monthKey: "2026-12" };

describe("usageCells", () => {
  it("人の枠は 3 段の日・月とセッション", () => {
    const cells = usageCells({ ...base, subjectTier: "person:p1", sessionId: "s1" });
    expect(cells.map(usageCellId)).toEqual([
      "org:anthropic\nday\n2026-12-09", "org:anthropic\nmonth\n2026-12",
      "company:sub1\nday\n2026-12-09", "company:sub1\nmonth\n2026-12",
      "person:p1\nday\n2026-12-09", "person:p1\nmonth\n2026-12",
      "person:p1\nsession\ns1",
    ]);
  });

  it("Cc 自身の枠・セッションの無い呼び出しはセッションを数えない", () => {
    expect(usageCells({ ...base, companyTier: "company:hq", subjectTier: "self", sessionId: "s1" })).toHaveLength(6);
    expect(usageCells({ ...base, subjectTier: "person:p1", sessionId: null })).toHaveLength(6);
  });
});

describe("lockOrder", () => {
  it("段の鍵を決まった順にそろえ、 重なりを除く", () => {
    expect(lockOrder(["person:p1", "org:anthropic", "company:sub1", "org:anthropic"])).toEqual(["company:sub1", "org:anthropic", "person:p1"]);
  });
});
