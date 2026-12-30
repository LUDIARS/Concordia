/**
 * Tendentia 呼び出し元トークン: Tendentia の collector だけが持つ秘密。
 *
 * - 効くのは Tendentia の委託名 (src/personal-contract/tendentia-grok.ts) の起動・開始時刻の照会・run を閉じる口だけ。
 *   設定の更新・セッションの起動・ほかの委託には効かない。一致しても持ち主本人の操作 (`self`) にはならない。
 * - body の `triggered_by` は誰でも書けるので、確かめに使わない。
 * - env `CONCORDIA_TENDENTIA_TOKEN` に無ければ受けない (fail-closed。別プロセスが持つ値なので乱数では作らない)。
 * - 起動時に 1 度だけ取り出して env から消す (Cc が起動する AI に受け継がせない。リモート呼び出し元トークンと同じ)。
 *
 * @implements spec/feature/tendentia-grok-delegation.md
 */

import { secureValuesMatch } from "./secure-compare.js";

/** トークンを与える env の名前。 */
export const TENDENTIA_CALLER_TOKEN_ENV = "CONCORDIA_TENDENTIA_TOKEN";

/** トークンを受けるヘッダー。 */
export const TENDENTIA_CALLER_TOKEN_HEADER = "x-concordia-tendentia-caller";

/** 短すぎる値は設定の誤りとして受けない (32 文字以上の乱数を前提にする)。 */
export const TENDENTIA_CALLER_TOKEN_MIN_LENGTH = 32;

/**
 * env からトークンを読み、env から消す。空・短すぎる値は未設定として扱う (消すのは同じ)。
 * Windows の env 名は大文字小文字を区別しないので、名前を正規化して全ての写しを消す。
 */
export function takeTendentiaCallerTokenFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let token: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== TENDENTIA_CALLER_TOKEN_ENV) continue;
    const value = env[key]?.trim();
    if (value && value.length >= TENDENTIA_CALLER_TOKEN_MIN_LENGTH && token === null) token = value;
    delete env[key];
  }
  return token;
}

/** 要求のヘッダーの値が、設定されたトークンと一致するか。どちらかが無ければ false。 */
export function tendentiaCallerVerified(presented: string | null | undefined, configured: string | null | undefined): boolean {
  const supplied = presented?.trim() ?? "";
  if (!configured || !supplied) return false;
  return secureValuesMatch(configured, supplied);
}
