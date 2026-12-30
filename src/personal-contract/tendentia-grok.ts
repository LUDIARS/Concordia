/**
 * Tendentia (持ち主のトレンド解析) が Grok に頼む委託の名前。
 *
 * 個人プロダクト `tendentia-grok` として個人契約で無人起動してよいのは、ここに載せた委託名だけ
 * (K.M. さん 2026-12-25)。関所 (launch-origin.ts)・ひな形・起動の形 (delegation/tendentia-grok/) が同じ一覧を見る。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

/** `PERSONAL_PRODUCT_LAUNCHES` に載せる名前。 */
export const TENDENTIA_GROK_PRODUCT = "tendentia-grok";

export const GROK_TREND_DAILY = "grok-trend-daily";
export const GROK_TREND_AUDIENCE_DAILY = "grok-trend-audience-daily";
export const GROK_TREND_CALENDAR = "grok-trend-calendar";
export const GROK_TREND_PROFILE_WORDS = "grok-trend-profile-words";
export const GROK_TREND_CAUSE_SAMPLES = "grok-trend-cause-samples";
export const GROK_TREND_CONTEXT = "grok-trend-context";
export const GROK_TREND_POPULATION = "grok-trend-population";
export const GROK_TREND_MISS_REVIEW = "grok-trend-miss-review";

export const TENDENTIA_GROK_CALL_NAMES: ReadonlySet<string> = new Set([
  GROK_TREND_DAILY, GROK_TREND_AUDIENCE_DAILY, GROK_TREND_CALENDAR, GROK_TREND_PROFILE_WORDS,
  GROK_TREND_CAUSE_SAMPLES, GROK_TREND_CONTEXT, GROK_TREND_POPULATION, GROK_TREND_MISS_REVIEW,
]);

export function isTendentiaGrokCallName(callName: string | null | undefined): boolean {
  return typeof callName === "string" && TENDENTIA_GROK_CALL_NAMES.has(callName);
}
