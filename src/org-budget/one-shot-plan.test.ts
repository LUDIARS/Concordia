import { describe, expect, it } from "vitest";
import { MICRO_USD_PER_USD } from "./budget-amount.js";
import {
  claudeOneShotPlan, codexOneShotEstimate, microUsdToCliBudget, ONE_SHOT_AGENTIC_BUDGET_USD, ONE_SHOT_AGENTIC_MAX_OUTPUT_TOKENS,
  ONE_SHOT_CLI_OVERHEAD_TOKENS, ONE_SHOT_CONTEXT_WINDOW_TOKENS, ONE_SHOT_TEXT_MAX_OUTPUT_TOKENS, ONE_SHOT_WEB_SEARCH_USES_PER_CALL,
} from "./one-shot-plan.js";

describe("claudeOneShotPlan (最大で見積もる、 D10)", () => {
  it("道具を使わない呼び出しは 1 回分 (入力の上限 + CLI の前置き、 出力の上限を全部) を予約し、 同じ額を CLI の上限にする", () => {
    const plan = claudeOneShotPlan({ model: "claude-sonnet-5", prompt: "abcd", imageCount: 0, toolsAllowed: false })!;
    // sonnet-5: 入力 3 USD/Mtok、 1 時間の書き込み 6、 出力 15。 入力は (1 × 2 + 前置き) を一番高い入力の単価で。
    const expected = Math.ceil((2 + ONE_SHOT_CLI_OVERHEAD_TOKENS) * 6 + ONE_SHOT_TEXT_MAX_OUTPUT_TOKENS * 15);
    expect(plan).toEqual({ estimate: { microUsd: expected, turns: 1 }, maxOutputTokens: ONE_SHOT_TEXT_MAX_OUTPUT_TOKENS, cliBudgetUsd: microUsdToCliBudget(expected) });
  });

  it("画像は 1 枚ごとに上限を足す", () => {
    const none = claudeOneShotPlan({ model: "claude-sonnet-5", prompt: "x", imageCount: 0, toolsAllowed: false })!;
    const two = claudeOneShotPlan({ model: "claude-sonnet-5", prompt: "x", imageCount: 2, toolsAllowed: false })!;
    expect(two.estimate.microUsd - none.estimate.microUsd).toBe(2 * 10_000 * 6);
  });

  it("道具を使う呼び出しは CLI の上限 + 最後の 1 回 (文脈の窓・出力・Web 検索を全部) を予約する", () => {
    const plan = claudeOneShotPlan({ model: "claude-haiku-4-5", prompt: "x", imageCount: 0, toolsAllowed: true, agenticBudgetUsd: 0.5 })!;
    // haiku-4-5: 入力 1、 1 時間の書き込み 2、 出力 5、 検索 1 回 0.01 USD。
    const lastCall = ONE_SHOT_CONTEXT_WINDOW_TOKENS * 2 + ONE_SHOT_AGENTIC_MAX_OUTPUT_TOKENS * 5 + ONE_SHOT_WEB_SEARCH_USES_PER_CALL * 0.01 * MICRO_USD_PER_USD;
    expect(plan.estimate).toEqual({ microUsd: 0.5 * MICRO_USD_PER_USD + Math.ceil(lastCall), turns: 1 });
    expect(plan.cliBudgetUsd).toBe("0.500000");
    expect(plan.maxOutputTokens).toBe(ONE_SHOT_AGENTIC_MAX_OUTPUT_TOKENS);
    const fallback = claudeOneShotPlan({ model: "claude-haiku-4-5", prompt: "x", imageCount: 0, toolsAllowed: true })!;
    expect(fallback.cliBudgetUsd).toBe(ONE_SHOT_AGENTIC_BUDGET_USD.toFixed(6));
  });

  it("単価の無いモデル・短い別名は見積もらない (null。 呼ばない)", () => {
    expect(claudeOneShotPlan({ model: "sonnet", prompt: "x", imageCount: 0, toolsAllowed: false })).toBeNull();
    expect(claudeOneShotPlan({ model: "claude-unknown-9", prompt: "x", imageCount: 0, toolsAllowed: true })).toBeNull();
  });

  it("壊れた値は受けない", () => {
    expect(() => claudeOneShotPlan({ model: "claude-sonnet-5", prompt: "x", imageCount: -1, toolsAllowed: false })).toThrow(RangeError);
    expect(() => claudeOneShotPlan({ model: "claude-sonnet-5", prompt: "x", imageCount: 0, toolsAllowed: true, agenticBudgetUsd: 0 })).toThrow(RangeError);
    expect(() => microUsdToCliBudget(0)).toThrow(RangeError);
  });
});

describe("codexOneShotEstimate", () => {
  it("Codex の 1 回の実行は最大の費用を出せないので見積もらない (閉じたまま)", () => {
    expect(codexOneShotEstimate({ model: "gpt-6-luna" })).toBeNull();
  });
});
