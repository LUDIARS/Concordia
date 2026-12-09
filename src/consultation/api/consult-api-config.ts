/**
 * 相談 API の設定を env から読む (adapter)。 env を読むのはここだけで、 判定は純関数が行う。
 * 値は呼ぶたびに読む (再起動なしで効く)。 不正な値は既定値に戻す。
 *
 * - 回数・費用の上限は組織キー予算 (spec org-key-budget §5.4) が持ち、 WebUI で変える。 B4 より前の env の上限
 *   (`CONCORDIA_CONSULT_DAILY_*`・`_SESSION_*`) と止めた依頼者の env (`CONCORDIA_CONSULT_BLOCKED_REQUESTERS`)・
 *   OpenAI の単価の env (`CONCORDIA_CONSULT_OPENAI_*_USD_*`) は読まない。 設定されていれば起動時に警告だけ出す。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §8・§9
 */
import { CONSULT_API_DEFAULT_HISTORY_MAX_TOKENS } from "./consult-api-limits.js";

export const CONSULT_ENV = {
  historyMaxTokens: "CONCORDIA_CONSULT_HISTORY_MAX_TOKENS",
  openAiEnabled: "CONCORDIA_CONSULT_OPENAI_ENABLED",
  webFetchAllowedDomains: "CONCORDIA_CONSULT_WEB_FETCH_ALLOWED_DOMAINS",
} as const;

/** B4 で読むのをやめた env (上限は組織キー予算へ、 止めた依頼者は管理者の一覧へ、 OpenAI の単価は単価表へ移した)。 */
export const RETIRED_CONSULT_ENV: readonly string[] = [
  "CONCORDIA_CONSULT_DAILY_TURN_LIMIT",
  "CONCORDIA_CONSULT_DAILY_USD_LIMIT",
  "CONCORDIA_CONSULT_SESSION_TURN_LIMIT",
  "CONCORDIA_CONSULT_SESSION_USD_LIMIT",
  "CONCORDIA_CONSULT_BLOCKED_REQUESTERS",
  "CONCORDIA_CONSULT_OPENAI_INPUT_USD_PER_MTOK",
  "CONCORDIA_CONSULT_OPENAI_CACHED_INPUT_USD_PER_MTOK",
  "CONCORDIA_CONSULT_OPENAI_OUTPUT_USD_PER_MTOK",
  "CONCORDIA_CONSULT_OPENAI_WEB_SEARCH_USD_PER_1K",
];

type Env = Readonly<Record<string, string | undefined>>;

/** 設定されている、 読むのをやめた env の名前 (値は返さない)。 */
export function retiredConsultEnvSet(env: Env): string[] {
  return RETIRED_CONSULT_ENV.filter((name) => (env[name]?.trim() ?? "") !== "");
}

function positiveNumber(value: string | undefined, fallback: number): number {
  const n = Number(value?.trim());
  return value?.trim() && Number.isFinite(n) && n > 0 ? n : fallback;
}

/** 履歴の推定トークン数の上限。 */
export function consultHistoryMaxTokensFromEnv(env: Env): number {
  return Math.floor(positiveNumber(env[CONSULT_ENV.historyMaxTokens], CONSULT_API_DEFAULT_HISTORY_MAX_TOKENS));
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
