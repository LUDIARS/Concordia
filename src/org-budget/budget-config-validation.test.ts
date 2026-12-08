import { describe, expect, it } from "vitest";
import { budgetLimit, NO_LIMIT } from "./budget-amount.js";
import { checkOrgReserve, validateBudgetConfig } from "./budget-config-validation.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";

describe("checkOrgReserve (CC-OKB-INV-04)", () => {
  it("子会社の合計 + 取り置き ≦ 組織の上限なら通す (ちょうどを含む)", () => {
    const org = orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: budgetLimit(20, null).microUsd! });
    expect(checkOrgReserve(org, [companyConfig("sub1", { month: budgetLimit(50, null) }), companyConfig("sub2", { month: budgetLimit(30, null) })])).toBeNull();
  });

  it("超えたら問題を返す。 本社の会社の段は合計に入れない", () => {
    const org = orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: 20_000_000 });
    const issue = checkOrgReserve(org, [
      companyConfig("sub1", { month: budgetLimit(50, null) }),
      companyConfig("sub2", { month: budgetLimit(30.000001, null) }),
      companyConfig("hq", { month: budgetLimit(1000, null) }),
    ]);
    expect(issue).toEqual({ code: "reserve_exceeded", vendor: "anthropic", subsidiaryMonthMicroUsd: 80_000_001, reserveMicroUsd: 20_000_000, orgMonthMicroUsd: 100_000_000 });
  });
});

describe("validateBudgetConfig", () => {
  const valid = {
    orgs: [orgConfig({ month: budgetLimit(100, null), reserveMicroUsd: 10_000_000 }), orgConfig({ month: budgetLimit(60, null) }, "openai")],
    companies: [companyConfig("sub1", { month: budgetLimit(50, null) }), companyConfig("hq", { month: NO_LIMIT })],
    subsidiaryIds: ["sub1"],
  };

  it("問題の無い設定は空", () => {
    expect(validateBudgetConfig(valid)).toEqual([]);
  });

  it("負の値・小数を受けない (ほかの検査より先に返す)", () => {
    const issues = validateBudgetConfig({
      ...valid,
      orgs: [orgConfig({ day: { microUsd: -1, turns: 1.5 }, reserveMicroUsd: -5 })],
      companies: [companyConfig("sub1", { maxSessions: -1, newcomerPerson: { day: { microUsd: 0.5, turns: null }, month: NO_LIMIT } })],
    });
    expect(issues.map((issue) => issue.code === "invalid_value" && issue.field)).toEqual([
      "org.anthropic.day.microUsd", "org.anthropic.day.turns", "org.anthropic.reserveMicroUsd",
      "company.sub1.newcomerPerson.day.microUsd", "company.sub1.maxSessions",
    ]);
  });

  it("必須の上限の欠け (組織の月・子会社の月)", () => {
    const issues = validateBudgetConfig({ orgs: [orgConfig({ month: NO_LIMIT })], companies: [companyConfig("sub1", { month: NO_LIMIT })], subsidiaryIds: ["sub1", "sub2", "hq"] });
    expect(issues).toEqual([
      { code: "org_month_missing", vendor: "anthropic" },
      { code: "company_month_missing", companyId: "sub1" },
      { code: "company_month_missing", companyId: "sub2" },
    ]);
  });

  it("取り置きはベンダーごとに確かめる", () => {
    const issues = validateBudgetConfig({ ...valid, orgs: [...valid.orgs.slice(0, 1), orgConfig({ month: budgetLimit(40, null) }, "openai")] });
    expect(issues).toContainEqual(expect.objectContaining({ code: "reserve_exceeded", vendor: "openai" }));
    expect(issues).toContainEqual({ code: "company_exceeds_org", companyId: "sub1", vendor: "openai", period: "month" });
  });

  it("会社の段の上限が組織の段の上限を超えない", () => {
    const issues = validateBudgetConfig({
      ...valid,
      orgs: [orgConfig({ day: budgetLimit(10, null), month: budgetLimit(100, null) })],
      companies: [companyConfig("hq", { day: budgetLimit(11, null), month: budgetLimit(10, null) })],
      subsidiaryIds: [],
    });
    expect(issues).toEqual([{ code: "company_exceeds_org", companyId: "hq", vendor: "anthropic", period: "day" }]);
  });

  it("人の既定が会社の段の上限を超えない", () => {
    const issues = validateBudgetConfig({
      ...valid,
      companies: [companyConfig("sub1", {
        day: budgetLimit(3, null),
        month: budgetLimit(50, null),
        verifiedPerson: { day: budgetLimit(5, null), month: budgetLimit(60, null) },
        newcomerPerson: { day: NO_LIMIT, month: budgetLimit(5, null) },
      })],
    });
    expect(issues).toEqual([
      { code: "person_default_exceeds_company", companyId: "sub1", which: "verified", period: "day" },
      { code: "person_default_exceeds_company", companyId: "sub1", which: "verified", period: "month" },
      { code: "person_default_exceeds_company", companyId: "sub1", which: "newcomer", period: "day" },
    ]);
  });
});
