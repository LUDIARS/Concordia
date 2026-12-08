import { describe, expect, it } from "vitest";
import { ORG_BUDGET_REFUSAL_REASONS, ORG_BUDGET_TEXT, orgBudgetRefusalResponse, orgBudgetRefusalText } from "./budget-refusal.js";

describe("決まった文 (CC-OKB-INV-08)", () => {
  it("理由ごとの文", () => {
    expect(orgBudgetRefusalText("person_day")).toBe("今日の相談の上限に達しました。明日もう一度お試しください。");
    expect(orgBudgetRefusalText("person_month")).toBe("今月の相談の上限に達しました。来月もう一度お試しください。");
    expect(orgBudgetRefusalText("session")).toBe(ORG_BUDGET_TEXT.session);
    expect(orgBudgetRefusalText("person_concurrency")).toBe(ORG_BUDGET_TEXT.personConcurrency);
    expect(orgBudgetRefusalText("stopped")).toBe("いまは相談を受け付けられません。管理者に連絡してください。");
    expect(orgBudgetRefusalText("blocked_requester")).toBe("この相談はお受けできません。");
    expect(orgBudgetRefusalText("requester_key_unavailable")).toBe(ORG_BUDGET_TEXT.unavailable);
  });

  it("会社・組織の段・Cc 自身の枠・会社の同時数・新しい依頼者の数では「上限」と言わない", () => {
    for (const reason of ["org_tier", "company_tier", "self_tier", "company_concurrency", "new_requester_cap"] as const) {
      expect(orgBudgetRefusalText(reason)).toBe(ORG_BUDGET_TEXT.busy);
      expect(orgBudgetRefusalText(reason)).not.toContain("上限");
    }
  });

  it("どの文にも数値・金額・割合を出さない", () => {
    for (const reason of ORG_BUDGET_REFUSAL_REASONS) {
      expect(orgBudgetRefusalText(reason)).not.toMatch(/[0-9０-９$＄%％円]|USD/);
    }
  });
});

describe("orgBudgetRefusalResponse", () => {
  it("予算は 402 budget_exhausted、 同時数は 429 session_cap_reached、 止めた依頼者は 403", () => {
    expect(orgBudgetRefusalResponse("person_day")).toEqual({ status: 402, error: `budget_exhausted: ${ORG_BUDGET_TEXT.personDay}`, text: ORG_BUDGET_TEXT.personDay });
    expect(orgBudgetRefusalResponse("company_concurrency")).toEqual({ status: 429, error: `session_cap_reached: ${ORG_BUDGET_TEXT.busy}`, text: ORG_BUDGET_TEXT.busy });
    expect(orgBudgetRefusalResponse("person_concurrency").status).toBe(429);
    expect(orgBudgetRefusalResponse("blocked_requester")).toEqual({ status: 403, error: "consult_requester_blocked", text: ORG_BUDGET_TEXT.blocked });
    expect(orgBudgetRefusalResponse("required_limit_missing").status).toBe(402);
  });
});
