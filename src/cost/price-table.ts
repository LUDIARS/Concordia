/**
 * モデル別の「等価 API 価格」テーブル (USD / 100万トークン)。
 *
 * LUDIARS のセッションはサブスク (claude -p) で動くため実課金はされないが、
 * 「もし API 従量課金だったらいくらか」 を概算する。 これが各セッションの
 * **想定コスト**。 cost-feed の costUsd と同じく「等価 API 価格の推定」基準。
 *
 * SRP: model id → 単価 の純粋な対応表 + キャッシュ係数のみ。 トークンを読む /
 * 合算するのは session-cost.ts、 表示は status-card / report 側。
 *
 * 価格根拠 (2026-06 時点, claude-api skill / platform.claude.com):
 *   Fable 5     $10 / $50      Opus 5.5   $4 / $20      Opus 5 / 4.x $5 / $25
 *   Sonnet 5/4.x $3 / $15
 *   Haiku 4.5   $1  / $5      Haiku 5.5 $0.10 / $0.50 (入力 10 万トークン超は $0.50 / $2.50。 表は高い方)
 * Codex / GPT 等 Claude 以外は権威ある単価を持たないため **意図的に未登録**。
 * 未登録モデルは session-cost 側で「未価格トークン」として加算し、 USD には
 * 混ぜず明示する (無言で 0 円扱いにしない = no-silent-fallback)。
 */

import { createHash } from "node:crypto";

/** 1 モデルの入出力単価 (USD / 100万トークン)。 */
export interface ModelPrice {
  inputPerMtok: number;
  outputPerMtok: number;
}

/** キャッシュ読み出しは入力単価の 0.1 倍 (Anthropic prompt caching)。 */
export const CACHE_READ_MULTIPLIER = 0.1;
/** 5 分 ephemeral キャッシュ書き込みは入力単価の 1.25 倍。 */
export const CACHE_WRITE_5M_MULTIPLIER = 1.25;
/** 1 時間 ephemeral キャッシュ書き込みは入力単価の 2.0 倍。 */
export const CACHE_WRITE_1H_MULTIPLIER = 2.0;

/**
 * model id 部分文字列 → 単価。 上から順に最初にマッチしたものを採用するので
 * より具体的な (新しい) ものを先に並べる。 例 "claude-opus-4-8" は "opus-4" の
 * 前に置く必要はないが、 legacy opus (4-1/4-0=高単価) を current opus (=安) と
 * 区別するため境界を明示する。
 */
const TABLE: Array<readonly [RegExp, ModelPrice]> = [
  [/fable-5|mythos-5|mythos-preview/, { inputPerMtok: 10, outputPerMtok: 50 }],
  // Opus 5.5 は Opus 5 より安い $4/$20。 "opus-5" にもマッチするため先に置く。
  [/opus-5-5/, { inputPerMtok: 4, outputPerMtok: 20 }],
  // Opus 5 は $5/$25 (Opus 4.5〜4.8 と同額)。
  [/opus-5/, { inputPerMtok: 5, outputPerMtok: 25 }],
  // current Opus (4.5〜4.8) は 1M ctx を long-context 割増なしの $5/$25。
  [/opus-4-(5|6|7|8)/, { inputPerMtok: 5, outputPerMtok: 25 }],
  // legacy Opus (4 / 4.1 / 3) は $15/$75。
  [/opus-4-(0|1)|opus-4\b|claude-3-opus|opus-3/, { inputPerMtok: 15, outputPerMtok: 75 }],
  [/sonnet-5/, { inputPerMtok: 3, outputPerMtok: 15 }],
  [/sonnet-4/, { inputPerMtok: 3, outputPerMtok: 15 }],
  [/sonnet-3-7|3-7-sonnet|claude-3-5-sonnet|sonnet-3-5/, { inputPerMtok: 3, outputPerMtok: 15 }],
  // Haiku 5.5 は 10 万トークンまでの入力で $0.10/$0.50、 超えると $0.50/$2.50。 表は 1 つの単価しか持てないので、
  // 組織キー予算の見積もりと精算が実額を下回らないよう、 高い方 (10 万トークン超) を載せる (2026-12-09 確認)。
  [/haiku-5/, { inputPerMtok: 0.5, outputPerMtok: 2.5 }],
  [/haiku-4/, { inputPerMtok: 1, outputPerMtok: 5 }],
  [/haiku-3-5|3-5-haiku/, { inputPerMtok: 0.8, outputPerMtok: 4 }],
  [/claude-3-haiku|haiku-3/, { inputPerMtok: 0.25, outputPerMtok: 1.25 }],
];

/**
 * model id から単価を引く。 Claude 系のみ登録。 未知 (codex / gpt 等) は null。
 * 大文字小文字は無視。 短い別名 ("opus" 等) は安全側に倒さず null を返す
 * (バージョン不明で誤った単価を当てない)。
 */
export function priceForModel(model: string | null | undefined): ModelPrice | null {
  if (!model) return null;
  const m = model.toLowerCase();
  for (const [re, price] of TABLE) {
    if (re.test(m)) return price;
  }
  return null;
}

/** Google Gemini Developer API Standard prices, USD per million tokens. */
export function geminiStandardPrice(model: string | null, atMs: number | null): (ModelPrice & { cachedInputPerMtok: number }) | null {
  // https://ai.google.dev/gemini-api/docs/pricing/#gemini-4-neon
  if (model === "gemini-4-neon") return { inputPerMtok: 3, cachedInputPerMtok: 0.15, outputPerMtok: 15 };
  // https://ai.google.dev/gemini-api/docs/pricing/#gemini-4-argon
  if (model !== "gemini-4-argon" || atMs === null) return null;
  return atMs < Date.UTC(2026, 11, 1)
    ? { inputPerMtok: 2, cachedInputPerMtok: 0.10, outputPerMtok: 10 }
    : { inputPerMtok: 4, cachedInputPerMtok: 0.20, outputPerMtok: 20 };
}

/** Anthropic の Web 検索の料金 (USD / 1 回。 1,000 回 10 USD)。 Web 取得はトークン代だけ。 */
export const ANTHROPIC_WEB_SEARCH_USD_PER_CALL = 10 / 1000;

/**
 * 組織キー (組織名義の API キー) で呼ぶときの単価 (USD / 100 万トークン、 道具は USD / 1 回)。
 * spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.4: 単価の無いモデルは呼ばない。
 */
export interface OrgKeyPrice {
  inputPerMtok: number;
  outputPerMtok: number;
  cacheReadPerMtok: number;
  cacheWrite5mPerMtok: number;
  cacheWrite1hPerMtok: number;
  /** Web 検索 1 回の料金。 null は単価が無い (検索を使う呼び出しは費用を確かめられない)。 */
  webSearchUsdPerCall: number | null;
}

export type OrgKeyVendor = "anthropic" | "openai";

/**
 * OpenAI の組織キーの単価 (USD / 100 万トークン)。 権威ある単価を確かめたモデルだけを載せる。
 * まだ 1 件も確かめていないので空 = OpenAI の経路は単価が無く、 組織キーでは呼ばない (fail-closed)。
 * 相談の env の単価 (CONCORDIA_CONSULT_OPENAI_*) は B4 で初期値として読み、 ここへ移す。
 */
const OPENAI_TABLE: Array<readonly [RegExp, Omit<OrgKeyPrice, "cacheWrite5mPerMtok" | "cacheWrite1hPerMtok">]> = [];

/** 組織キーで呼ぶモデルの単価。 単価が無ければ null (呼ばない)。 */
export function orgKeyPrice(vendor: OrgKeyVendor, model: string | null | undefined): OrgKeyPrice | null {
  if (!model) return null;
  if (vendor === "anthropic") {
    const price = priceForModel(model);
    if (!price) return null;
    return {
      inputPerMtok: price.inputPerMtok,
      outputPerMtok: price.outputPerMtok,
      cacheReadPerMtok: price.inputPerMtok * CACHE_READ_MULTIPLIER,
      cacheWrite5mPerMtok: price.inputPerMtok * CACHE_WRITE_5M_MULTIPLIER,
      cacheWrite1hPerMtok: price.inputPerMtok * CACHE_WRITE_1H_MULTIPLIER,
      webSearchUsdPerCall: ANTHROPIC_WEB_SEARCH_USD_PER_CALL,
    };
  }
  const m = model.toLowerCase();
  for (const [re, price] of OPENAI_TABLE) {
    // OpenAI はキャッシュ書き込みの割増が無い (入力と同額)。
    if (re.test(m)) return { ...price, cacheWrite5mPerMtok: price.inputPerMtok, cacheWrite1hPerMtok: price.inputPerMtok };
  }
  return null;
}

/**
 * 単価表の版 (内容の SHA-256 の先頭 16 桁)。 組織キーの台帳の行に残し、 どの単価で計上したかを後から確かめられるようにする。
 * 表・係数・道具の料金のどれかが変われば値が変わる。
 */
export function priceTableVersion(): string {
  const canonical = JSON.stringify({
    anthropic: TABLE.map(([re, price]) => [re.source, price.inputPerMtok, price.outputPerMtok]),
    openai: OPENAI_TABLE.map(([re, price]) => [re.source, price]),
    multipliers: [CACHE_READ_MULTIPLIER, CACHE_WRITE_5M_MULTIPLIER, CACHE_WRITE_1H_MULTIPLIER],
    anthropicWebSearchUsdPerCall: ANTHROPIC_WEB_SEARCH_USD_PER_CALL,
  });
  return createHash("sha256").update(canonical, "utf8").digest("hex").slice(0, 16);
}
