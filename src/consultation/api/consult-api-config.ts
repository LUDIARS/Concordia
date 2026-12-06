/**
 * 相談 API の設定を env から読む (adapter)。 env を読むのはここだけで、 判定は純関数 (consult-api-limits.ts など) が行う。
 * 値は呼ぶたびに読む (再起動なしで効く)。 不正な値は既定値に戻す。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §8・§9
 */
import { CONSULT_API_DEFAULT_LIMITS, type ConsultApiLimits } from "./consult-api-limits.js";
import { parseBlockedRequesters } from "./consult-api-requester.js";

export const CONSULT_ENV = {
  dailyTurns: "CONCORDIA_CONSULT_DAILY_TURN_LIMIT",
  dailyUsd: "CONCORDIA_CONSULT_DAILY_USD_LIMIT",
  sessionTurns: "CONCORDIA_CONSULT_SESSION_TURN_LIMIT",
  sessionUsd: "CONCORDIA_CONSULT_SESSION_USD_LIMIT",
  historyMaxTokens: "CONCORDIA_CONSULT_HISTORY_MAX_TOKENS",
  blockedRequesters: "CONCORDIA_CONSULT_BLOCKED_REQUESTERS",
  openAiEnabled: "CONCORDIA_CONSULT_OPENAI_ENABLED",
  webFetchAllowedDomains: "CONCORDIA_CONSULT_WEB_FETCH_ALLOWED_DOMAINS",
  openAiInputUsdPerMtok: "CONCORDIA_CONSULT_OPENAI_INPUT_USD_PER_MTOK",
  openAiCachedInputUsdPerMtok: "CONCORDIA_CONSULT_OPENAI_CACHED_INPUT_USD_PER_MTOK",
  openAiOutputUsdPerMtok: "CONCORDIA_CONSULT_OPENAI_OUTPUT_USD_PER_MTOK",
  openAiWebSearchUsdPer1k: "CONCORDIA_CONSULT_OPENAI_WEB_SEARCH_USD_PER_1K",
} as const;

type Env = Readonly<Record<string, string | undefined>>;

function positiveNumber(value: string | undefined, fallback: number): number {
  const n = Number(value?.trim());
  return value?.trim() && Number.isFinite(n) && n > 0 ? n : fallback;
}

function nonNegativeNumber(value: string | undefined): number | null {
  const n = Number(value?.trim());
  return value?.trim() && Number.isFinite(n) && n >= 0 ? n : null;
}

export function consultApiLimitsFromEnv(env: Env): ConsultApiLimits {
  const d = CONSULT_API_DEFAULT_LIMITS;
  return {
    dailyTurns: Math.floor(positiveNumber(env[CONSULT_ENV.dailyTurns], d.dailyTurns)),
    dailyUsd: positiveNumber(env[CONSULT_ENV.dailyUsd], d.dailyUsd),
    sessionTurns: Math.floor(positiveNumber(env[CONSULT_ENV.sessionTurns], d.sessionTurns)),
    sessionUsd: positiveNumber(env[CONSULT_ENV.sessionUsd], d.sessionUsd),
    historyMaxTokens: Math.floor(positiveNumber(env[CONSULT_ENV.historyMaxTokens], d.historyMaxTokens)),
  };
}

export function consultBlockedRequestersFromEnv(env: Env): Set<string> {
  return parseBlockedRequesters(env[CONSULT_ENV.blockedRequesters]);
}

/** OpenAI (Astra) の経路を開けるか。 実キーでの確認が済むまで既定は閉じる (`1` / `true` のときだけ開く)。 */
export function consultOpenAiEnabledFromEnv(env: Env): boolean {
  return /^(1|true|yes|on)$/i.test(env[CONSULT_ENV.openAiEnabled]?.trim() ?? "");
}

const DOMAIN = /^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z]{2,63}(?:\/[^\s]*)?$/;

/** Web 取得 (web_fetch) を許すドメイン。 未設定なら null (Console の Capabilities の設定と API の既定に従う)。 */
export function consultWebFetchAllowedDomainsFromEnv(env: Env): string[] | null {
  const domains = (env[CONSULT_ENV.webFetchAllowedDomains] ?? "")
    .split(/[\s,]+/).map((d) => d.trim().toLowerCase()).filter((d) => DOMAIN.test(d));
  return domains.length > 0 ? [...new Set(domains)] : null;
}

export interface OpenAiConsultPrice {
  inputPerMtok: number;
  cachedInputPerMtok: number;
  outputPerMtok: number;
  /** Web 検索 1,000 回あたり。 未設定なら null (検索したターンは費用を計上できない)。 */
  webSearchPer1k: number | null;
}

/** OpenAI の単価 (USD / 100 万トークン)。 入力と出力の両方が無ければ null (費用を計上できない)。 */
export function openAiConsultPriceFromEnv(env: Env): OpenAiConsultPrice | null {
  const input = nonNegativeNumber(env[CONSULT_ENV.openAiInputUsdPerMtok]);
  const output = nonNegativeNumber(env[CONSULT_ENV.openAiOutputUsdPerMtok]);
  if (input === null || output === null) return null;
  return { inputPerMtok: input, cachedInputPerMtok: nonNegativeNumber(env[CONSULT_ENV.openAiCachedInputUsdPerMtok]) ?? input, outputPerMtok: output,
    webSearchPer1k: nonNegativeNumber(env[CONSULT_ENV.openAiWebSearchUsdPer1k]) };
}
