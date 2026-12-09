/** @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1 の 6 — 同時セッション上限で断った文の取り出し */
import { describe, expect, it } from "vitest";
import { orgBudgetRefusalResponse } from "../org-budget/budget-refusal.js";
import { sessionCapRefusalText, SESSION_CAP_ERROR_PREFIX } from "./company-session-cap.js";

describe("sessionCapRefusalText", () => {
  it("recovers the human-facing text only from a session-cap error", () => {
    expect(sessionCapRefusalText(`HTTP 429: ${SESSION_CAP_ERROR_PREFIX}ほかの相談が進んでいます。`)).toBe("ほかの相談が進んでいます。");
    expect(sessionCapRefusalText("budget_exhausted: 予算切れ")).toBeNull();
  });

  it("reads the concurrency refusal that the organization key budget returns", () => {
    for (const reason of ["person_concurrency", "company_concurrency"] as const) {
      const response = orgBudgetRefusalResponse(reason);
      expect(response.status).toBe(429);
      expect(sessionCapRefusalText(`HTTP 429: ${response.error}`)).toBe(response.text);
    }
  });
});
