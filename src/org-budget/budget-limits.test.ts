import { describe, expect, it } from "vitest";
import { budgetLimit, NO_LIMIT } from "./budget-amount.js";
import { ORG_BUDGET_DEFAULTS } from "./budget-defaults.js";
import { maxNewRequestersPerDay, maxSessionsPerPerson, resolvePersonLimits, resolveSubjectLimits } from "./budget-limits.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";

const person = (verified: boolean, override: Parameters<typeof resolvePersonLimits>[1]["override"] = null) =>
  ({ personId: "p1", companyId: "sub1", verified, override });

describe("resolvePersonLimits", () => {
  it("新しい依頼者は低い既定 (日 1 USD・10 回、 月 5 USD・50 回)", () => {
    const limits = resolvePersonLimits(null, person(false));
    expect(limits.day).toEqual({ microUsd: 1_000_000, turns: 10 });
    expect(limits.month).toEqual({ microUsd: 5_000_000, turns: 50 });
    expect(limits.session).toEqual({ microUsd: 3_000_000, turns: 30 });
  });

  it("確認済みは会社の既定 (無ければ初期値の日 5 USD・月 30 USD)", () => {
    expect(resolvePersonLimits(null, person(true)).month).toEqual(ORG_BUDGET_DEFAULTS.verifiedPerson.month);
    const company = companyConfig("sub1", { verifiedPerson: { day: budgetLimit(2, 5), month: budgetLimit(8, 40) }, session: budgetLimit(1, 3) });
    expect(resolvePersonLimits(company, person(true))).toEqual({ day: budgetLimit(2, 5), month: budgetLimit(8, 40), session: budgetLimit(1, 3) });
  });

  it("会社が新しい依頼者の既定を持てばそれを使う", () => {
    const company = companyConfig("sub1", { newcomerPerson: { day: budgetLimit(0.5, 2), month: budgetLimit(2, 10) } });
    expect(resolvePersonLimits(company, person(false)).day).toEqual(budgetLimit(0.5, 2));
  });

  it("人ごとの上書きは項目ごとに既定より優先する", () => {
    const limits = resolvePersonLimits(null, person(false, { month: budgetLimit(50, null) }));
    expect(limits.month).toEqual(budgetLimit(50, null));
    expect(limits.day).toEqual(ORG_BUDGET_DEFAULTS.newcomerPerson.day);
  });
});

describe("resolveSubjectLimits (必須の上限、 CC-OKB-INV-03)", () => {
  const subject = { kind: "person", personId: "p1", companyId: "sub1" } as const;

  it("組織の段・子会社の会社の段があれば 3 段を返す", () => {
    const result = resolveSubjectLimits({ vendor: "anthropic", subject, org: orgConfig(), company: companyConfig("sub1"), person: person(false), self: null });
    expect(result.ok).toBe(true);
    if (!result.ok) return;
    expect(result.tiers.map((tier) => tier.tier.kind)).toEqual(["org", "company", "person"]);
    expect(result.tiers[0]!.session).toBeNull();
    expect(result.tiers[2]!.session).toEqual(ORG_BUDGET_DEFAULTS.session);
  });

  it("組織の段の月が無い・別ベンダーの設定なら呼ばない", () => {
    const none = resolveSubjectLimits({ vendor: "anthropic", subject, org: null, company: companyConfig("sub1"), person: null, self: null });
    expect(none).toEqual({ ok: false, missing: [{ kind: "org_month", vendor: "anthropic" }] });
    const noMonth = resolveSubjectLimits({ vendor: "anthropic", subject, org: orgConfig({ month: NO_LIMIT }), company: companyConfig("sub1"), person: null, self: null });
    expect(noMonth.ok).toBe(false);
    const otherVendor = resolveSubjectLimits({ vendor: "openai", subject, org: orgConfig(), company: companyConfig("sub1"), person: null, self: null });
    expect(otherVendor).toEqual({ ok: false, missing: [{ kind: "org_month", vendor: "openai" }] });
  });

  it("子会社の会社の段の月が無ければ呼ばない (欠けたものを全部返す)", () => {
    const result = resolveSubjectLimits({ vendor: "anthropic", subject, org: null, company: null, person: null, self: null });
    expect(result).toEqual({ ok: false, missing: [{ kind: "org_month", vendor: "anthropic" }, { kind: "company_month", companyId: "sub1" }] });
  });

  it("人の月の上限が無い上書きは必須の欠け", () => {
    const result = resolveSubjectLimits({
      vendor: "anthropic", subject, org: orgConfig(), company: companyConfig("sub1"),
      person: person(true, { month: NO_LIMIT }), self: null,
    });
    expect(result).toEqual({ ok: false, missing: [{ kind: "person_month", personId: "p1" }] });
  });

  it("本社の会社の段は任意。 Cc 自身は本社と自身の枠に入る", () => {
    const result = resolveSubjectLimits({ vendor: "anthropic", subject: { kind: "self" }, org: orgConfig(), company: null, person: null, self: { day: budgetLimit(1, null), month: NO_LIMIT } });
    expect(result.ok).toBe(true);
    if (!result.ok) return;
    expect(result.tiers[1]).toEqual({ tier: { kind: "company", companyId: "hq" }, day: NO_LIMIT, month: NO_LIMIT, session: null });
    expect(result.tiers[2]).toEqual({ tier: { kind: "self" }, day: budgetLimit(1, null), month: NO_LIMIT, session: null });
  });

  it("人の設定が無ければ新しい依頼者として扱う", () => {
    const result = resolveSubjectLimits({ vendor: "anthropic", subject, org: orgConfig(), company: companyConfig("sub1"), person: null, self: null });
    expect(result.ok && result.tiers[2]!.day).toEqual(ORG_BUDGET_DEFAULTS.newcomerPerson.day);
  });

  it("主体と食い違う設定は受けない", () => {
    expect(() => resolveSubjectLimits({ vendor: "anthropic", subject, org: orgConfig(), company: companyConfig("sub2"), person: null, self: null })).toThrow();
    expect(() => resolveSubjectLimits({ vendor: "anthropic", subject, org: orgConfig(), company: companyConfig("sub1"), person: { ...person(false), personId: "p2" }, self: null })).toThrow();
  });
});

describe("会社の数の上限", () => {
  it("新しい依頼者の数は子会社 10・本社 20 (会社の設定が優先)", () => {
    expect(maxNewRequestersPerDay(null, "sub1")).toBe(10);
    expect(maxNewRequestersPerDay(null, "hq")).toBe(20);
    expect(maxNewRequestersPerDay(companyConfig("sub1", { maxNewRequestersPerDay: 0 }), "sub1")).toBe(0);
  });

  it("人ごとの同時セッションは 2 (会社の設定が優先)", () => {
    expect(maxSessionsPerPerson(null)).toBe(2);
    expect(maxSessionsPerPerson(companyConfig("sub1", { maxSessionsPerPerson: 1 }))).toBe(1);
  });
});
