import { describe, expect, it } from "vitest";
import { OrgBudgetApiError } from "./org-budget-api.js";
import { describeError, describeIssue, describeLookup, fmtLimit, parseLimitValue, percentOf, remainingMessage, usageRatio, usedOf } from "./org-budget-format.js";

// 組織キー予算の画面の純関数 (spec/feature/org-key-budget.md §7.1・§7.2 D7)。
describe("組織キー予算の表示の純関数", () => {
  it("使用の割合は精算済みと予約中を足し、USD と回数の大きいほうを採る", () => {
    const used = usedOf({ settled: { usd: 1, turns: 2 }, reserved: { usd: 0.5, turns: 0 } });
    expect(used).toEqual({ usd: 1.5, turns: 2 });
    expect(usageRatio(used, { usd: 5, turns: 4 })).toBe(0.5);
    expect(usageRatio(used, { usd: 3, turns: null })).toBe(0.5);
    expect(usageRatio(used, { usd: null, turns: null })).toBeNull();
    expect(usageRatio(used, null)).toBeNull();
    expect(usageRatio({ usd: 0, turns: 0 }, { usd: 0, turns: null })).toBe(1);
  });

  it("割合を % にする (使っていれば 1% 以上、上限なしは null)", () => {
    expect(percentOf(null)).toBeNull();
    expect(percentOf(0)).toBe(0);
    expect(percentOf(0.001)).toBe(1);
    expect(percentOf(0.8)).toBe(80);
    expect(percentOf(12)).toBe(999);
  });

  it("本人へ伝える文は割合だけで、金額を含めない", () => {
    expect(remainingMessage(40, 12)).toBe("今日は上限の 40% を使っています、今月は上限の 12% を使っています。");
    expect(remainingMessage(null, 3)).toContain("今日は上限なし");
    expect(remainingMessage(40, 12)).not.toContain("USD");
  });

  it("上限を短い文にする", () => {
    expect(fmtLimit({ usd: 5, turns: 50 })).toBe("5.00 USD・50 回");
    expect(fmtLimit({ usd: null, turns: null })).toBe("上限なし");
    expect(fmtLimit(null)).toBe("上限なし");
  });

  it("入力欄の値を読む (空欄は null、負や読めない値は undefined)", () => {
    expect(parseLimitValue("", false)).toBeNull();
    expect(parseLimitValue(" 1.5 ", false)).toBe(1.5);
    expect(parseLimitValue("1.5", true)).toBeUndefined();
    expect(parseLimitValue("-1", false)).toBeUndefined();
    expect(parseLimitValue("abc", false)).toBeUndefined();
  });

  it("保存で断られた問題を文にする", () => {
    expect(describeIssue({ code: "company_month_missing", companyId: "sub-a" }, () => "A 社")).toBe("A 社 の会社の段に月の USD の上限が要ります");
    expect(describeIssue({ code: "reserve_exceeded", vendor: "anthropic", subsidiaryMonthMicroUsd: 90_000_000, reserveMicroUsd: 20_000_000, orgMonthMicroUsd: 100_000_000 }))
      .toBe("Anthropic: 子会社の月の合計 90.00 USD と取り置き 20.00 USD が、組織の段の月 100.00 USD を超えます");
    expect(describeIssue({ code: "person_default_exceeds_company", companyId: "sub-a", which: "newcomer", period: "day" }))
      .toBe("sub-a の新しい依頼者の既定 (日) が、会社の段の上限を超えます");
  });

  it("失敗を見出しと問題の一覧にする (issues と本文の形の検査の両方)", () => {
    const error = new OrgBudgetApiError(400, "invalid_config", [{ code: "org_month_missing", vendor: "openai" }], { fieldErrors: { reserve_usd: ["Expected number"] } });
    expect(describeError(error)).toEqual({
      title: "設定が保存の条件を満たしません (400)",
      items: ["OpenAI の組織の段に月の USD の上限が要ります", "reserve_usd: Expected number"],
    });
    expect(describeError(new Error("boom"))).toEqual({ title: "boom", items: [] });
  });

  it("ID で探した結果の文 (鍵の読み込まれていない版があれば、 見つからないを「無い」と言い切らない)", () => {
    expect(describeLookup(1, [])).toBe("この ID の行が 1 件見つかりました。");
    expect(describeLookup(0, [])).toContain("見つかりませんでした");
    const partial = describeLookup(0, [2, 3]);
    expect(partial).toContain("v2・v3");
    expect(partial).toContain("探せていません");
  });
});
