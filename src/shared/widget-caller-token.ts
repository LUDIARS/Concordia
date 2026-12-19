/**
 * ウィジェット呼び出し元トークン: 本人の iPhone ウィジェット向けブリッジ (`tools/widget-bridge.mjs`) だけが持つ秘密。
 *
 * - 受けるのは本人の入口 API (`/v1/owner-entry/*`) と `POST /v1/sessions/:id/inject` の `source="owner-widget"` だけ。
 *   管理トークンと違い、設定や名簿の更新には効かない (CC-UL-INV-13)。
 * - env `CONCORDIA_WIDGET_CALLER_TOKEN` に無ければ受けない (fail-closed。乱数では作らない: 別プロセスが持つ値のため)。
 * - 32 文字未満は設定誤りとして未設定扱い。
 * - 起動時に 1 度だけ取り出して env から消す (Cc が起動する AI セッションに受け継がせない)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md (本人のウィジェットからの入口)
 */

import { secureValuesMatch } from "./secure-compare.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:8f06de72 */
import augurContract_0a765a4c from './widget-caller-token.contract.js'; /* augur-inject:contract-predicate:22700293 */

/** ウィジェット呼び出し元トークンを与える env の名前。 */
export const WIDGET_CALLER_TOKEN_ENV = "CONCORDIA_WIDGET_CALLER_TOKEN";

/** ウィジェット呼び出し元トークンを受けるヘッダー。 */
export const WIDGET_CALLER_TOKEN_HEADER = "x-concordia-widget-caller";

/** 短すぎる値は設定の誤りとして受けない (32 文字以上の乱数を前提にする)。 */
export const WIDGET_CALLER_TOKEN_MIN_LENGTH = 32;

/**
 * env からトークンを読み、env から消す。空・短すぎる値は未設定として扱う (消すのは同じ)。
 * Windows の env 名は大文字小文字を区別しないので、名前を正規化して全ての写しを消す。
 */
export function takeWidgetCallerTokenFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let token: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== WIDGET_CALLER_TOKEN_ENV) continue;
    const value = env[key]?.trim();
    if (value && value.length >= WIDGET_CALLER_TOKEN_MIN_LENGTH && token === null) token = value;
    delete env[key];
  }
  return token;
}

/** 要求のヘッダーの値が、設定されたトークンと一致するか。どちらかが無ければ false。 */
export function widgetCallerVerified(
  presented: string | null | undefined,
  configured: string | null | undefined,
): boolean {
  const supplied = presented?.trim() ?? "";
  if (!configured || configured.length < WIDGET_CALLER_TOKEN_MIN_LENGTH || !supplied) return false;
  return secureValuesMatch(configured, supplied);
}
// @ts-expect-error augur-inject
widgetCallerVerified = contract(widgetCallerVerified, { ...augurContract_0a765a4c, contractId: 'owner-widget-entry-C-2201', mode: 'observe', sample: 1, where: 'src/shared/widget-caller-token.ts:40', rule: 'contract-wrap', id: '0a765a4c' }); /* augur-inject:contract-wrap:0a765a4c */
