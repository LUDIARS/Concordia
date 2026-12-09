/**
 * 相談 API の 1 回の呼び出しの単価と、 予算が足りないときに道具の回数を減らす段 (純関数)。
 *
 * - 単価: 呼ぶモデルと、 サーバー側の切り替え (`fallbacks: "default"`) で応答しうるモデルのうち、 項目ごとに高い方
 *   (worstOrgKeyPrice)。 1 つでも単価が無ければ null (呼ばない)。 OpenAI は単価表が空なので今は null。
 * - 相談 API はプロンプトキャッシュを 5 分でしか書かないので、 見積もりでは 1 時間の書き込みの単価を 5 分の単価にそろえる
 *   (精算は応答の usage の内訳で、 単価表のままの単価を使う)。
 * - 道具の回数の段: (検索, 取得) を半分ずつ減らし、 (1, 1) → (1, 0) → (0, 0) で終える。 予算に収まる最初の段で予約する。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2 の 1
 */
import { orgKeyPrice, type OrgKeyPrice } from "../../cost/price-table.js";
import { worstOrgKeyPrice } from "../../org-budget/budget-estimate.js";
import type { OrgBudgetVendor } from "../../org-budget/budget-tier.js";

/** Anthropic のサーバー側の切り替えで応答しうるモデル (呼ぶモデルに足して、 高い方の単価で見積もる)。 */
export const ANTHROPIC_FALLBACK_CANDIDATES: readonly string[] = ["claude-opus-5-5", "claude-opus-5", "claude-opus-4-8"];

/** 見積もりに使う単価。 null は単価が無い (呼ばない)。 */
export function consultCallPrice(vendor: OrgBudgetVendor, model: string): OrgKeyPrice | null {
  const models = vendor === "anthropic" ? [model, ...ANTHROPIC_FALLBACK_CANDIDATES] : [model];
  const worst = worstOrgKeyPrice(models.map((m) => orgKeyPrice(vendor, m)));
  if (!worst) return null;
  // 1 時間のキャッシュは書かない (要求の cache_control は 5 分)。
  return { ...worst, cacheWrite1hPerMtok: worst.cacheWrite5mPerMtok };
}

export interface ToolAllowance {
  webSearch: number;
  webFetch: number;
}

/** 道具の回数を減らす段 (最初が元の回数、 最後が (0, 0))。 0 より大きい回数は半分 (切り捨て、 1 未満にしない) ずつ減らす。 */
export function allowanceLadder(full: ToolAllowance): ToolAllowance[] {
  const steps: ToolAllowance[] = [];
  const push = (step: ToolAllowance) => {
    const last = steps[steps.length - 1];
    if (!last || last.webSearch !== step.webSearch || last.webFetch !== step.webFetch) steps.push(step);
  };
  const halve = (n: number) => (n > 1 ? Math.floor(n / 2) : n);
  let search = Math.max(0, Math.floor(full.webSearch));
  let fetch = Math.max(0, Math.floor(full.webFetch));
  push({ webSearch: search, webFetch: fetch });
  while (search > 1 || fetch > 1) {
    search = halve(search);
    fetch = halve(fetch);
    push({ webSearch: search, webFetch: fetch });
  }
  push({ webSearch: search, webFetch: 0 });
  push({ webSearch: 0, webFetch: 0 });
  return steps;
}
