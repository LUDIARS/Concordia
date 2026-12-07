/**
 * 内部トークン: Concordia 自身の Bot の adapter (Discord・Slack。本体と chat-worker) だけが持つ秘密
 * (spec/feature/personal-contract-auto-stop.md「行為者の受け取り」)。
 *
 * Cc のローカル HTTP API は AI セッションからも呼べる。起動・回答・inject の要求に付く行為者
 * (`requester_*_user_id`・`actor_user_id`・`answerer`) と、`discord:` / `slack:` の出所は、Bot が gateway で
 * 確かめた人を表すので、このトークンを付けた要求からだけ受け取る。トークンが無い構成では行為者を受けない
 * (fail-closed)。
 *
 * 値は env `CONCORDIA_INTERNAL_ACTOR_TOKEN` から起動時に 1 度だけ取り出し、env から消す (管理トークンと同じ。
 * Cc が起動する AI セッションは env を受け継ぐため)。送る側 (Bot の adapter) は `internalActorHeaders()` を付ける。
 */

import { secureValuesMatch } from "./secure-compare.js";

/** 内部トークンを与える env の名前。本体 (server) と chat-worker の両方に同じ値を与える。 */
export const INTERNAL_ACTOR_TOKEN_ENV = "CONCORDIA_INTERNAL_ACTOR_TOKEN";

/** 内部トークンを受けるヘッダー。 */
export const INTERNAL_ACTOR_TOKEN_HEADER = "x-concordia-internal-token";

/**
 * env から内部トークンを読み、env から消す。空文字・空白だけは未設定。
 * Windows の env 名は大文字小文字を区別しないので、名前を正規化して全ての写しを消す。
 */
export function takeInternalActorTokenFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let token: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== INTERNAL_ACTOR_TOKEN_ENV) continue;
    const value = env[key]?.trim();
    if (value && token === null) token = value;
    delete env[key];
  }
  return token;
}

/** 要求のヘッダーの値が、設定された内部トークンと一致するか。どちらかが無ければ false。 */
export function internalActorVerified(presented: string | null | undefined, configured: string | null | undefined): boolean {
  if (!configured || !presented) return false;
  return secureValuesMatch(configured, presented.trim());
}

let outboundToken: string | null = null;

/** Bot の adapter が Cc へ送る要求に付けるトークンを決める (プロセスの起動時に 1 度)。 */
export function setOutboundInternalActorToken(token: string | null): void {
  outboundToken = token;
}

/** Bot の adapter が Cc へ送る要求に付けるヘッダー。トークンが無ければ空。 */
export function internalActorHeaders(): Record<string, string> {
  return outboundToken ? { [INTERNAL_ACTOR_TOKEN_HEADER]: outboundToken } : {};
}
