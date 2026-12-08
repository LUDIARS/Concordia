/**
 * 組織キーの 1 回の呼び出しの最大の費用の見積もり (純関数)。 予約はこの額で取る (持ち主の判断 D10: 最大で見積もる)。
 * 分からない費用を少なく見積もらない (§6.2)。
 *
 * - 入力: system・履歴・添付・道具の結果を多めに数える。 文は今の推定 (ASCII 4 文字で 1、 それ以外 1 文字で 1) の 2 倍、
 *   画像は 1 枚 10,000、 PDF は 1 ページ 10,000 (ページ数が分からなければ 100 ページ) とする。
 * - キャッシュ書き込みの割増も最大 (入力・5 分・1 時間の書き込みのうち高い単価) で数える。
 * - 出力: `max_tokens` を全部使ったとして数える。
 * - 道具: Web 検索は残りの `max_uses` を全部使い、 結果が 1 回 `searchResultTokens` 入力に入るとする。
 *   Web 取得は `max_content_tokens` を本文の上限として、 残りの `max_uses` 回分を入力に足す。
 * - 1 回の呼び出しの中でサーバーが道具を回すと、 そのたびに文脈を読み直す。 `samplingIterations` (既定 1 + 道具の回数) 回読むとし、
 *   2 回目からは文脈の全部 (入力 + 道具の結果 + 出力) を読み直すとして数える。
 * - 単価の無いモデルが 1 つでも候補にあれば見積もらない (null。 呼ばない)。
 *
 * 費用は micro-USD。 1 トークンの USD / 100 万トークンの単価は、 そのまま 1 トークンあたりの micro-USD になる。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2 の 1
 */
import { MICRO_USD_PER_USD, type BudgetAmount } from "./budget-amount.js";
import type { OrgKeyPrice } from "../cost/price-table.js";

/** 文の推定 (ASCII 4 文字で 1、 それ以外 1 文字で 1) に掛ける余裕。 */
export const ESTIMATE_TEXT_MARGIN = 2;
/** 画像 1 枚の入力トークンの上限として数える値。 */
export const ESTIMATE_IMAGE_TOKENS = 10_000;
/** PDF 1 ページ (文と頁の画像) の入力トークンの上限として数える値。 */
export const ESTIMATE_PDF_PAGE_TOKENS = 10_000;
/** PDF のページ数が分からないときに数えるページ数。 */
export const ESTIMATE_PDF_UNKNOWN_PAGES = 100;
/** Web 検索 1 回の結果が入力に入る量の上限として数える値。 */
export const ESTIMATE_WEB_SEARCH_RESULT_TOKENS = 10_000;

export type EstimateInputPart =
  | { kind: "text"; text: string }
  | { kind: "image" }
  | { kind: "pdf"; pages: number | null };

/** 文の入力トークンの上限 (今の推定の ESTIMATE_TEXT_MARGIN 倍)。 */
export function textTokensUpperBound(text: string): number {
  let ascii = 0;
  let other = 0;
  for (const ch of text) {
    if (ch.charCodeAt(0) < 0x80) ascii += 1;
    else other += 1;
  }
  return (Math.ceil(ascii / 4) + other) * ESTIMATE_TEXT_MARGIN;
}

/** 送るもの全部の入力トークンの上限。 */
export function inputTokensUpperBound(parts: readonly EstimateInputPart[]): number {
  let total = 0;
  for (const part of parts) {
    if (part.kind === "text") total += textTokensUpperBound(part.text);
    else if (part.kind === "image") total += ESTIMATE_IMAGE_TOKENS;
    else {
      const pages = part.pages !== null && Number.isInteger(part.pages) && part.pages > 0 ? part.pages : ESTIMATE_PDF_UNKNOWN_PAGES;
      total += pages * ESTIMATE_PDF_PAGE_TOKENS;
    }
  }
  return total;
}

/** 候補のモデル (fallback を含む) の単価のうち、 項目ごとに高い方。 1 つでも単価が無ければ null。 */
export function worstOrgKeyPrice(prices: ReadonlyArray<OrgKeyPrice | null>): OrgKeyPrice | null {
  if (prices.length === 0 || prices.some((price) => price === null)) return null;
  const known = prices as readonly OrgKeyPrice[];
  const max = (pick: (price: OrgKeyPrice) => number): number => Math.max(...known.map(pick));
  return {
    inputPerMtok: max((p) => p.inputPerMtok),
    outputPerMtok: max((p) => p.outputPerMtok),
    cacheReadPerMtok: max((p) => p.cacheReadPerMtok),
    cacheWrite5mPerMtok: max((p) => p.cacheWrite5mPerMtok),
    cacheWrite1hPerMtok: max((p) => p.cacheWrite1hPerMtok),
    webSearchUsdPerCall: known.some((p) => p.webSearchUsdPerCall === null) ? null : max((p) => p.webSearchUsdPerCall ?? 0),
  };
}

export interface CallEstimateInput {
  /** 候補のモデルの中で一番高い単価 (worstOrgKeyPrice)。 */
  price: OrgKeyPrice | null;
  /** 送るもの全部の入力トークンの上限 (inputTokensUpperBound)。 */
  inputTokens: number;
  /** `max_tokens`。 */
  maxOutputTokens: number;
  /** Web 検索の残りの `max_uses` (使わなければ 0)。 */
  webSearchUses: number;
  /** Web 取得の残りの `max_uses` と `max_content_tokens` (使わなければ null)。 */
  webFetch: { uses: number; maxContentTokens: number } | null;
  /** 1 回の呼び出しの中で文脈を読み直す回数の上限。 省けば 1 + 道具の回数。 */
  samplingIterations?: number;
  /** ターンの初めの呼び出しなら true (回数を 1 回分取る)。 */
  countsTurn: boolean;
}

function nonNegativeInteger(value: number, name: string): number {
  if (!Number.isInteger(value) || value < 0) throw new RangeError(`${name} must be a non-negative integer: ${value}`);
  return value;
}

/** 1 回の呼び出しの最大の費用。 単価が分からなければ null (費用を確かめられないので呼ばない)。 */
export function estimateCallMaxCost(input: CallEstimateInput): BudgetAmount | null {
  const { price } = input;
  if (!price) return null;
  const inputTokens = nonNegativeInteger(input.inputTokens, "inputTokens");
  const maxOutputTokens = nonNegativeInteger(input.maxOutputTokens, "maxOutputTokens");
  const searchUses = nonNegativeInteger(input.webSearchUses, "webSearchUses");
  const fetchUses = input.webFetch ? nonNegativeInteger(input.webFetch.uses, "webFetch.uses") : 0;
  const fetchContent = input.webFetch ? nonNegativeInteger(input.webFetch.maxContentTokens, "webFetch.maxContentTokens") : 0;
  if (searchUses > 0 && price.webSearchUsdPerCall === null) return null;
  const iterations = nonNegativeInteger(input.samplingIterations ?? 1 + searchUses + fetchUses, "samplingIterations");

  // 最初の読み込みは送るものだけ。 2 回目からは、 呼び出しの中で足されうるもの (道具の結果と出力) を含めた全部を読み直す。
  const appendedTokens = searchUses * ESTIMATE_WEB_SEARCH_RESULT_TOKENS + fetchUses * fetchContent + maxOutputTokens;
  const billedInputTokens = inputTokens + Math.max(0, iterations - 1) * (inputTokens + appendedTokens);
  const inputRate = Math.max(price.inputPerMtok, price.cacheWrite5mPerMtok, price.cacheWrite1hPerMtok, price.cacheReadPerMtok);
  const microUsd = billedInputTokens * inputRate
    + maxOutputTokens * price.outputPerMtok
    + searchUses * (price.webSearchUsdPerCall ?? 0) * MICRO_USD_PER_USD;
  return { microUsd: Math.ceil(microUsd), turns: input.countsTurn ? 1 : 0 };
}
