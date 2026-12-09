/**
 * Cc 自身のワンショットの最大の費用の見積もりと、 CLI に渡す上限 (純関数)。 予約はこの額で取る (持ち主の判断 D10)。
 *
 * Claude (`claude -p --bare`):
 * - 出力の上限を `CLAUDE_CODE_MAX_OUTPUT_TOKENS` で決める (1 回の API 呼び出しの `max_tokens`)。
 * - 道具を使わない呼び出し (conversationOnly: `--tools=`) は API を 1 回だけ呼ぶ。 送るもの (プロンプト・画像) と
 *   CLI の system prompt の上限を入力に、 出力の上限を全部使ったとして見積もる。 その額を `--max-budget-usd` にも渡す。
 * - 道具を使う呼び出しは API を何回呼ぶか決まらない。 CLI の `--max-budget-usd` (agenticBudget) で全体を抑え、
 *   CLI が予算を確かめるのは呼び出しの後なので、 最後の 1 回分 (文脈の窓をいっぱいに読み、 出力の上限と Web 検索を
 *   全部使う) を足して予約する。 並行の子エージェント (Agent・Task の道具) は呼び出しが重なり、 この上限を外れるので使わせない。
 * - 単価の無いモデルは見積もらない (null。 呼ばない)。
 *
 * Codex (`codex exec`): 1 回の実行の中で何回モデルを呼ぶか・出力の上限を CLI で固定できないので見積もらない (null)。
 * 組織キーの OpenAI の単価も単価表にまだ無い。 見積もれない呼び出しは予約が通らず、 起動しない (閉じたまま)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2 の 1
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT) §10.2
 */
import { MICRO_USD_PER_USD, type BudgetAmount } from "./budget-amount.js";
import { estimateCallMaxCost, inputTokensUpperBound, worstOrgKeyPrice, type EstimateInputPart } from "./budget-estimate.js";
import { orgKeyPrice } from "../cost/price-table.js";

/** CLI の system prompt と道具の定義として入力に足す量の上限。 */
export const ONE_SHOT_CLI_OVERHEAD_TOKENS = 40_000;
/** 道具を使わない呼び出しの出力の上限 (`CLAUDE_CODE_MAX_OUTPUT_TOKENS`)。 */
export const ONE_SHOT_TEXT_MAX_OUTPUT_TOKENS = 16_000;
/** 道具を使う呼び出しの 1 回の出力の上限 (ファイルを書く道具の入力も出力に入る)。 */
export const ONE_SHOT_AGENTIC_MAX_OUTPUT_TOKENS = 32_000;
/** 道具を使う呼び出しの最後の 1 回が読む文脈の上限 (今のモデルの文脈の窓の最大)。 */
export const ONE_SHOT_CONTEXT_WINDOW_TOKENS = 1_000_000;
/** 道具を使う呼び出しの最後の 1 回で使いうる Web 検索の回数。 */
export const ONE_SHOT_WEB_SEARCH_USES_PER_CALL = 8;
/** 道具を使う呼び出しの全体の上限 (`--max-budget-usd`) の既定 (USD)。 */
export const ONE_SHOT_AGENTIC_BUDGET_USD = 1;
/** 道具を使う呼び出しで使わせない道具 (並行の子エージェント)。 */
export const ONE_SHOT_DISALLOWED_TOOLS: readonly string[] = Object.freeze(["Agent", "Task"]);

export interface ClaudeOneShotPlanInput {
  /** 解決済みのモデル ID (`--model` に渡すもの)。 */
  model: string;
  prompt: string;
  imageCount: number;
  /** 道具を使うか (conversationOnly でなければ true)。 */
  toolsAllowed: boolean;
  /** 道具を使う呼び出しの全体の上限 (USD)。 省けば ONE_SHOT_AGENTIC_BUDGET_USD。 */
  agenticBudgetUsd?: number;
}

export interface ClaudeOneShotPlan {
  /** 予約する額 (回数は 1 回分)。 */
  estimate: BudgetAmount;
  /** `CLAUDE_CODE_MAX_OUTPUT_TOKENS` に渡す値。 */
  maxOutputTokens: number;
  /** `--max-budget-usd` に渡す値 (USD の文字列)。 */
  cliBudgetUsd: string;
}

/** micro-USD を `--max-budget-usd` の文字列にする (小数 6 桁、 切り捨て。 CLI の上限が予約を超えないように)。 */
export function microUsdToCliBudget(microUsd: number): string {
  if (!Number.isInteger(microUsd) || microUsd <= 0) throw new RangeError(`microUsd must be a positive integer: ${microUsd}`);
  return (microUsd / MICRO_USD_PER_USD).toFixed(6);
}

function budgetMicroUsd(usd: number): number {
  if (!Number.isFinite(usd) || usd <= 0) throw new RangeError(`agenticBudgetUsd must be positive: ${usd}`);
  return Math.floor(usd * MICRO_USD_PER_USD);
}

/** `claude -p` のワンショットの予約額と CLI の上限。 単価が無ければ null (呼ばない)。 */
export function claudeOneShotPlan(input: ClaudeOneShotPlanInput): ClaudeOneShotPlan | null {
  if (!Number.isInteger(input.imageCount) || input.imageCount < 0) throw new RangeError(`imageCount must be a non-negative integer: ${input.imageCount}`);
  const price = worstOrgKeyPrice([orgKeyPrice("anthropic", input.model)]);
  if (!price) return null;
  if (!input.toolsAllowed) {
    const parts: EstimateInputPart[] = [{ kind: "text", text: input.prompt }, ...Array.from({ length: input.imageCount }, () => ({ kind: "image" as const }))];
    const estimate = estimateCallMaxCost({
      price,
      inputTokens: inputTokensUpperBound(parts) + ONE_SHOT_CLI_OVERHEAD_TOKENS,
      maxOutputTokens: ONE_SHOT_TEXT_MAX_OUTPUT_TOKENS,
      webSearchUses: 0,
      webFetch: null,
      samplingIterations: 1,
      countsTurn: true,
    });
    if (!estimate) return null;
    return { estimate, maxOutputTokens: ONE_SHOT_TEXT_MAX_OUTPUT_TOKENS, cliBudgetUsd: microUsdToCliBudget(estimate.microUsd) };
  }
  const budget = budgetMicroUsd(input.agenticBudgetUsd ?? ONE_SHOT_AGENTIC_BUDGET_USD);
  const lastCall = estimateCallMaxCost({
    price,
    inputTokens: ONE_SHOT_CONTEXT_WINDOW_TOKENS,
    maxOutputTokens: ONE_SHOT_AGENTIC_MAX_OUTPUT_TOKENS,
    webSearchUses: ONE_SHOT_WEB_SEARCH_USES_PER_CALL,
    webFetch: null,
    // 文脈の窓をいっぱいに読む 1 回として数える (窓より多くは読めない)。
    samplingIterations: 1,
    countsTurn: true,
  });
  if (!lastCall) return null;
  return {
    estimate: { microUsd: budget + lastCall.microUsd, turns: lastCall.turns },
    maxOutputTokens: ONE_SHOT_AGENTIC_MAX_OUTPUT_TOKENS,
    cliBudgetUsd: microUsdToCliBudget(budget),
  };
}

/**
 * `codex exec` のワンショットの予約額。 1 回の実行の中のモデルの呼び出しの回数と出力の上限を CLI で固定できないので、
 * 最大の費用を出せない。 常に null (予約が通らず、 起動しない)。
 */
export function codexOneShotEstimate(_input: { model: string }): BudgetAmount | null {
  return null;
}
