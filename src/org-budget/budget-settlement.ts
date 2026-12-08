/**
 * 組織キーの 1 回の呼び出しの精算 (純関数)。 応答の usage から実額を出し、 予約をそれに置き換える。
 *
 * - 実額: 入力・キャッシュ読み出し・キャッシュ書き込み (5 分・1 時間)・出力のトークン × 単価 + Web 検索の回数 × 料金。
 *   Web 取得はトークン代だけ (本文は入力のトークンに入る)。
 * - 実額が出せない (応答のモデルに単価が無い・usage が無い) ときは、 見積もり額のまま `estimated` の印を付ける。
 *   期限を過ぎた予約も同じ (§6.2 の 5)。 分からない費用を少なく見積もらない。
 * - 回数は予約で取った分をそのまま確定する (ターンの初めに 1 回分)。
 * - 実額が見積もりを上回っても実額で記録する (台帳は実際の費用の監査のため。 予約の上限を超えたことは集計に現れる)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2 の 4・5
 */
import { MICRO_USD_PER_USD, type BudgetAmount } from "./budget-amount.js";
import type { OrgKeyPrice } from "../cost/price-table.js";

/** 応答の usage (呼び出し 1 回分。 pause_turn・道具の往復を含めた合計)。 */
export interface OrgKeyCallUsage {
  inputTokens: number;
  cacheReadTokens: number;
  cacheWrite5mTokens: number;
  cacheWrite1hTokens: number;
  outputTokens: number;
  webSearchRequests: number;
  webFetchRequests: number;
}

export function emptyOrgKeyCallUsage(): OrgKeyCallUsage {
  return { inputTokens: 0, cacheReadTokens: 0, cacheWrite5mTokens: 0, cacheWrite1hTokens: 0, outputTokens: 0, webSearchRequests: 0, webFetchRequests: 0 };
}

function isCount(value: number): boolean {
  return Number.isInteger(value) && value >= 0;
}

/** 実額 (micro-USD、 切り上げ)。 単価が無い・usage の値が壊れている・検索の料金が分からないときは null。 */
export function actualCallCostMicroUsd(price: OrgKeyPrice | null, usage: OrgKeyCallUsage): number | null {
  if (!price) return null;
  const counts = [usage.inputTokens, usage.cacheReadTokens, usage.cacheWrite5mTokens, usage.cacheWrite1hTokens, usage.outputTokens, usage.webSearchRequests, usage.webFetchRequests];
  if (!counts.every(isCount)) return null;
  if (usage.webSearchRequests > 0 && price.webSearchUsdPerCall === null) return null;
  const microUsd = usage.inputTokens * price.inputPerMtok
    + usage.cacheReadTokens * price.cacheReadPerMtok
    + usage.cacheWrite5mTokens * price.cacheWrite5mPerMtok
    + usage.cacheWrite1hTokens * price.cacheWrite1hPerMtok
    + usage.outputTokens * price.outputPerMtok
    + usage.webSearchRequests * (price.webSearchUsdPerCall ?? 0) * MICRO_USD_PER_USD;
  return Math.ceil(microUsd);
}

export interface SettledAmount {
  amount: BudgetAmount;
  /** 実額が分からず見積もり額で確定したか。 */
  estimated: boolean;
}

/** 予約を確定する額。 実額が無ければ見積もり額 (`estimated`)。 */
export function settleReservation(reserved: BudgetAmount, actualMicroUsd: number | null): SettledAmount {
  if (actualMicroUsd === null) return { amount: { ...reserved }, estimated: true };
  if (!isCount(actualMicroUsd)) throw new RangeError(`actualMicroUsd must be a non-negative integer: ${actualMicroUsd}`);
  return { amount: { microUsd: actualMicroUsd, turns: reserved.turns }, estimated: false };
}

/** 期限を過ぎた予約を見積もり額のまま確定する (§6.2 の 5)。 */
export function settleExpiredReservation(reserved: BudgetAmount): SettledAmount {
  return settleReservation(reserved, null);
}

/** 予約が期限を過ぎたか。 */
export function isReservationExpired(expiresAtMs: number, nowMs: number): boolean {
  return nowMs >= expiresAtMs;
}
