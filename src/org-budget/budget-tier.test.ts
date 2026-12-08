import { describe, expect, it } from "vitest";
import { budgetTierKey, companyIdOf, HEAD_OFFICE_COMPANY_ID, parseBudgetTierKey, subjectTiers, type BudgetTier } from "./budget-tier.js";

describe("budget-tier", () => {
  it("段の鍵は往復できる", () => {
    const tiers: BudgetTier[] = [
      { kind: "org", vendor: "anthropic" },
      { kind: "org", vendor: "openai" },
      { kind: "company", companyId: "sub:with:colon" },
      { kind: "person", personId: "p1" },
      { kind: "self" },
    ];
    for (const tier of tiers) expect(parseBudgetTierKey(budgetTierKey(tier))).toEqual(tier);
    expect(budgetTierKey({ kind: "org", vendor: "anthropic" })).toBe("org:anthropic");
    expect(budgetTierKey({ kind: "self" })).toBe("self");
  });

  it("知らない形の鍵は null", () => {
    for (const key of ["", "org:gemini", "company:", "person", "x:1", ":a"]) expect(parseBudgetTierKey(key)).toBeNull();
  });

  it("受付の子会社が無ければ本社", () => {
    expect(companyIdOf(null)).toBe(HEAD_OFFICE_COMPANY_ID);
    expect(companyIdOf("  ")).toBe(HEAD_OFFICE_COMPANY_ID);
    expect(companyIdOf(" sub1 ")).toBe("sub1");
  });

  it("呼び出しは組織・会社・枠の 3 段に入る。 Cc 自身は本社の段", () => {
    expect(subjectTiers({ kind: "person", personId: "p1", companyId: "sub1" }, "anthropic")).toEqual([
      { kind: "org", vendor: "anthropic" },
      { kind: "company", companyId: "sub1" },
      { kind: "person", personId: "p1" },
    ]);
    expect(subjectTiers({ kind: "self" }, "openai")).toEqual([
      { kind: "org", vendor: "openai" },
      { kind: "company", companyId: HEAD_OFFICE_COMPANY_ID },
      { kind: "self" },
    ]);
  });
});
