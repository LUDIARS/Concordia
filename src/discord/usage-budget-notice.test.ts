import { describe, expect, it } from "vitest";
import * as notice from "./usage-budget-notice.js";
import { budgetRefusalText } from "./usage-budget-notice.js";

describe("budgetRefusalText", () => {
  it("extracts the refusal text from the admin spawn error", () => {
    expect(budgetRefusalText("budget_exhausted: あなたの今月の予算を使い切りました")).toBe("あなたの今月の予算を使い切りました");
    expect(budgetRefusalText("session spawn failed")).toBeNull();
  });
});

// 2026-12-06 (neco 決定): 予算の 80% / 100% の知らせは Discord/Slack へ届けない (WebUI で見る)。
describe("usage budget notice delivery", () => {
  it("is no longer provided", () => {
    expect("deliverUsageBudgetNotice" in notice).toBe(false);
  });
});
