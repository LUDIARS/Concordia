import { describe, expect, it } from "vitest";
import { orgKeyPrice, type OrgKeyPrice } from "../cost/price-table.js";
import {
  ESTIMATE_IMAGE_TOKENS, ESTIMATE_PDF_PAGE_TOKENS, ESTIMATE_PDF_UNKNOWN_PAGES, ESTIMATE_WEB_SEARCH_RESULT_TOKENS,
  estimateCallMaxCost, inputTokensUpperBound, textTokensUpperBound, worstOrgKeyPrice,
} from "./budget-estimate.js";
import { actualCallCostMicroUsd } from "./budget-settlement.js";

const opus55 = orgKeyPrice("anthropic", "claude-opus-5-5")!;
const plain: OrgKeyPrice = { inputPerMtok: 1, outputPerMtok: 2, cacheReadPerMtok: 0.1, cacheWrite5mPerMtok: 1.25, cacheWrite1hPerMtok: 2, webSearchUsdPerCall: 0.01 };

describe("入力トークンの上限", () => {
  it("文は今の推定の 2 倍 (ASCII 4 文字で 1、 それ以外 1 文字で 1)", () => {
    expect(textTokensUpperBound("abcd")).toBe(2);
    expect(textTokensUpperBound("abcde")).toBe(4);
    expect(textTokensUpperBound("相談")).toBe(4);
    expect(textTokensUpperBound("")).toBe(0);
  });

  it("画像・PDF は固定の上限。 ページ数が分からない PDF は 100 ページとみなす", () => {
    expect(inputTokensUpperBound([{ kind: "image" }, { kind: "pdf", pages: 3 }])).toBe(ESTIMATE_IMAGE_TOKENS + 3 * ESTIMATE_PDF_PAGE_TOKENS);
    expect(inputTokensUpperBound([{ kind: "pdf", pages: null }])).toBe(ESTIMATE_PDF_UNKNOWN_PAGES * ESTIMATE_PDF_PAGE_TOKENS);
    expect(inputTokensUpperBound([{ kind: "pdf", pages: 0 }])).toBe(ESTIMATE_PDF_UNKNOWN_PAGES * ESTIMATE_PDF_PAGE_TOKENS);
    expect(inputTokensUpperBound([{ kind: "text", text: "abcd" }, { kind: "text", text: "相" }])).toBe(4);
  });
});

describe("worstOrgKeyPrice", () => {
  it("候補の単価を項目ごとに高い方にそろえる", () => {
    const cheap = orgKeyPrice("anthropic", "claude-haiku-4-5")!;
    expect(worstOrgKeyPrice([cheap, opus55])).toEqual(opus55);
  });

  it("単価の無い候補が 1 つでもあれば null (呼ばない)", () => {
    expect(worstOrgKeyPrice([opus55, null])).toBeNull();
    expect(worstOrgKeyPrice([])).toBeNull();
  });

  it("検索の料金が分からない候補があれば検索の料金は null", () => {
    expect(worstOrgKeyPrice([plain, { ...plain, webSearchUsdPerCall: null }])!.webSearchUsdPerCall).toBeNull();
  });
});

describe("estimateCallMaxCost (最大で見積もる)", () => {
  it("道具なし: 入力は一番高い入力の単価 (キャッシュ書き込み 1 時間の割増)、 出力は max_tokens 全部", () => {
    const amount = estimateCallMaxCost({ price: plain, inputTokens: 1000, maxOutputTokens: 500, webSearchUses: 0, webFetch: null, countsTurn: true });
    // 1000 × 2 (1 時間の書き込み) + 500 × 2 = 3000 micro-USD
    expect(amount).toEqual({ microUsd: 3000, turns: 1 });
  });

  it("ターンの途中の呼び出しは回数を取らない", () => {
    expect(estimateCallMaxCost({ price: plain, inputTokens: 0, maxOutputTokens: 0, webSearchUses: 0, webFetch: null, countsTurn: false })).toEqual({ microUsd: 0, turns: 0 });
  });

  it("道具を回す分だけ文脈の読み直しと検索の料金を足す", () => {
    const amount = estimateCallMaxCost({
      price: plain, inputTokens: 1000, maxOutputTokens: 100, webSearchUses: 1, webFetch: { uses: 1, maxContentTokens: 2000 }, countsTurn: true,
    })!;
    const appended = ESTIMATE_WEB_SEARCH_RESULT_TOKENS + 2000 + 100;
    // 読み直しは 3 回 (1 + 検索 1 + 取得 1)。 2 回目からは足されうるもの全部を含める。
    const input = 1000 + 2 * (1000 + appended);
    expect(amount.microUsd).toBe(input * 2 + 100 * 2 + 10_000);
  });

  it("読み直しの回数を明示できる", () => {
    const amount = estimateCallMaxCost({ price: plain, inputTokens: 100, maxOutputTokens: 0, webSearchUses: 0, webFetch: null, samplingIterations: 3, countsTurn: false });
    expect(amount!.microUsd).toBe((100 + 2 * 100) * 2);
  });

  it("どんな usage でも、 見積もりの範囲に収まる実額は見積もりを超えない", () => {
    const estimate = estimateCallMaxCost({ price: opus55, inputTokens: 20_000, maxOutputTokens: 16_000, webSearchUses: 0, webFetch: null, countsTurn: true })!;
    const worstActual = actualCallCostMicroUsd(opus55, {
      inputTokens: 0, cacheReadTokens: 0, cacheWrite5mTokens: 0, cacheWrite1hTokens: 20_000, outputTokens: 16_000, webSearchRequests: 0, webFetchRequests: 0,
    })!;
    expect(worstActual).toBeLessThanOrEqual(estimate.microUsd);
  });

  it("単価が無い・検索の料金が無いのに検索するなら見積もらない", () => {
    expect(estimateCallMaxCost({ price: null, inputTokens: 1, maxOutputTokens: 1, webSearchUses: 0, webFetch: null, countsTurn: true })).toBeNull();
    expect(estimateCallMaxCost({ price: { ...plain, webSearchUsdPerCall: null }, inputTokens: 1, maxOutputTokens: 1, webSearchUses: 1, webFetch: null, countsTurn: true })).toBeNull();
  });

  it("負・小数の数は受けない", () => {
    expect(() => estimateCallMaxCost({ price: plain, inputTokens: -1, maxOutputTokens: 1, webSearchUses: 0, webFetch: null, countsTurn: true })).toThrow(RangeError);
    expect(() => estimateCallMaxCost({ price: plain, inputTokens: 1, maxOutputTokens: 1.5, webSearchUses: 0, webFetch: null, countsTurn: true })).toThrow(RangeError);
  });
});
