/**
 * 組織キー予算の量の単位 (純関数)。 費用は整数の micro-USD (1 USD = 1,000,000) で持ち、 足し引きで誤差を出さない。
 * 回数はターンの数 (ターンの初めの予約で 1 回分)。
 *
 * - 上限 (BudgetLimit) の null は「その単位には上限を持たない」。 必須の上限が欠けているかは budget-limits.ts が見る。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.4 (USD と回数)
 */

export const MICRO_USD_PER_USD = 1_000_000;

/** 使った量・予約する量。 */
export interface BudgetAmount {
  microUsd: number;
  turns: number;
}

/** 1 つの段・期間の上限。 null はその単位に上限が無い。 */
export interface BudgetLimit {
  microUsd: number | null;
  turns: number | null;
}

export const ZERO_AMOUNT: BudgetAmount = Object.freeze({ microUsd: 0, turns: 0 });
export const NO_LIMIT: BudgetLimit = Object.freeze({ microUsd: null, turns: null });

/** USD を micro-USD にする (四捨五入)。 負・非有限の値は受けない。 */
export function usdToMicroUsd(usd: number): number {
  if (!Number.isFinite(usd) || usd < 0) throw new RangeError(`usd must be a finite non-negative number: ${usd}`);
  return Math.round(usd * MICRO_USD_PER_USD);
}

export function microUsdToUsd(microUsd: number): number {
  return microUsd / MICRO_USD_PER_USD;
}

/** USD と回数から上限を作る (WebUI・既定値の入口)。 */
export function budgetLimit(usd: number | null, turns: number | null): BudgetLimit {
  return { microUsd: usd === null ? null : usdToMicroUsd(usd), turns };
}

export function addAmounts(a: BudgetAmount, b: BudgetAmount): BudgetAmount {
  return { microUsd: a.microUsd + b.microUsd, turns: a.turns + b.turns };
}

export function subtractAmounts(a: BudgetAmount, b: BudgetAmount): BudgetAmount {
  return { microUsd: a.microUsd - b.microUsd, turns: a.turns - b.turns };
}

/** 「使った量 + 今回の量」が上限以下か。 上限の無い単位は通す。 */
export function fitsWithin(used: BudgetAmount, request: BudgetAmount, limit: BudgetLimit): boolean {
  if (limit.microUsd !== null && used.microUsd + request.microUsd > limit.microUsd) return false;
  if (limit.turns !== null && used.turns + request.turns > limit.turns) return false;
  return true;
}

/** 上限の値として正しいか (null か、 0 以上の有限の整数)。 */
export function isValidLimitValue(value: number | null): boolean {
  return value === null || (Number.isInteger(value) && value >= 0);
}
