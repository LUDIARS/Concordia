import { describe, it, expect } from "vitest";
import {
  ANTHROPIC_WEB_SEARCH_USD_PER_CALL, CACHE_READ_MULTIPLIER, CACHE_WRITE_1H_MULTIPLIER, CACHE_WRITE_5M_MULTIPLIER, orgKeyPrice, priceForModel, priceTableVersion,
} from "./price-table.js";

describe("priceForModel", () => {
  it("Opus 5.5 は $4/$20 (Opus 5 より安い)", () => {
    expect(priceForModel("claude-opus-5-5")).toEqual({ inputPerMtok: 4, outputPerMtok: 20 });
  });
  it("Opus 5 は $5/$25 (5.5 の規則に引っ張られない)", () => {
    expect(priceForModel("claude-opus-5")).toEqual({ inputPerMtok: 5, outputPerMtok: 25 });
  });
  it("current Opus (4.5〜4.8) は $5/$25", () => {
    for (const m of ["claude-opus-4-8", "claude-opus-4-7", "claude-opus-4-6", "claude-opus-4-5"]) {
      expect(priceForModel(m)).toEqual({ inputPerMtok: 5, outputPerMtok: 25 });
    }
  });
  it("Sonnet 4.x は $3/$15、 Haiku 4.5 は $1/$5", () => {
    expect(priceForModel("claude-sonnet-5")).toEqual({ inputPerMtok: 3, outputPerMtok: 15 });
    expect(priceForModel("claude-sonnet-4-6")).toEqual({ inputPerMtok: 3, outputPerMtok: 15 });
    expect(priceForModel("claude-haiku-4-5")).toEqual({ inputPerMtok: 1, outputPerMtok: 5 });
  });
  it("Fable 5 / Mythos は $10/$50", () => {
    expect(priceForModel("claude-fable-5-1")).toEqual({ inputPerMtok: 10, outputPerMtok: 50 });
    expect(priceForModel("claude-fable-5")).toEqual({ inputPerMtok: 10, outputPerMtok: 50 });
    expect(priceForModel("claude-mythos-5")).toEqual({ inputPerMtok: 10, outputPerMtok: 50 });
  });
  it("legacy Opus (4 / 4.1) は $15/$75", () => {
    expect(priceForModel("claude-opus-4-1")).toEqual({ inputPerMtok: 15, outputPerMtok: 75 });
    expect(priceForModel("claude-opus-4-0")).toEqual({ inputPerMtok: 15, outputPerMtok: 75 });
  });
  it("大文字小文字を無視する", () => {
    expect(priceForModel("Claude-Opus-4-8")).toEqual({ inputPerMtok: 5, outputPerMtok: 25 });
  });
  it("未知 (codex/gpt) / 空 は null (誤った単価を当てない)", () => {
    expect(priceForModel("gpt-5-codex")).toBeNull();
    expect(priceForModel("o4-mini")).toBeNull();
    expect(priceForModel(null)).toBeNull();
    expect(priceForModel("")).toBeNull();
  });
});

describe("orgKeyPrice (組織キーの単価)", () => {
  it("Anthropic は単価表から、 キャッシュの係数と Web 検索の料金を付ける", () => {
    expect(orgKeyPrice("anthropic", "claude-opus-5-5")).toEqual({
      inputPerMtok: 4, outputPerMtok: 20, cacheReadPerMtok: 4 * CACHE_READ_MULTIPLIER,
      cacheWrite5mPerMtok: 4 * CACHE_WRITE_5M_MULTIPLIER, cacheWrite1hPerMtok: 4 * CACHE_WRITE_1H_MULTIPLIER,
      webSearchUsdPerCall: ANTHROPIC_WEB_SEARCH_USD_PER_CALL,
    });
    expect(ANTHROPIC_WEB_SEARCH_USD_PER_CALL).toBe(0.01);
  });

  it("単価の無いモデル・まだ確かめていない OpenAI は null (呼ばない)", () => {
    expect(orgKeyPrice("anthropic", "opus")).toBeNull();
    expect(orgKeyPrice("anthropic", null)).toBeNull();
    expect(orgKeyPrice("openai", "gpt-5.5")).toBeNull();
  });
});

describe("priceTableVersion (単価表の版)", () => {
  it("内容のハッシュの先頭 16 桁で、 呼ぶたびに同じ", () => {
    expect(priceTableVersion()).toMatch(/^[0-9a-f]{16}$/);
    expect(priceTableVersion()).toBe(priceTableVersion());
  });
});
