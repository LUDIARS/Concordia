/**
 * リモート呼び出し元トークン: 本人専用のリモート MCP (Duet = claude.ai の Claude から本社 PC を操作する窓口。
 * Excubitor の spec/feature/remote-mcp-duet.md) だけが持つ秘密。
 *
 * - 受けるのはセッションの起動 (`POST /v1/admin/spawn-session`) だけ。管理トークンと違い、設定や名簿の更新には効かない。
 * - 一致した起動は持ち主本人の直接の操作 (`self`) として扱う。Duet は本人の個人ツールで、リモート MCP は
 *   本人の Cloudflare Access ログインと OAuth を確かめてから呼ぶため (K.M. さん 2026-12-12「1 扱う」)。
 * - env `CONCORDIA_REMOTE_CALLER_TOKEN` に無ければ受けない (fail-closed。乱数では作らない: 別プロセスが持つ値のため)。
 * - 起動時に 1 度だけ取り出して env から消す (Cc が起動する AI セッションに受け継がせない。管理トークンと同じ)。
 *
 * @implements spec/feature/personal-contract-auto-stop.md (リモート MCP からの起動)
 */

import { secureValuesMatch } from "./secure-compare.js";

/** リモート呼び出し元トークンを与える env の名前。 */
export const REMOTE_CALLER_TOKEN_ENV = "CONCORDIA_REMOTE_CALLER_TOKEN";

/** リモート呼び出し元トークンを受けるヘッダー。 */
export const REMOTE_CALLER_TOKEN_HEADER = "x-concordia-remote-caller";

/** 短すぎる値は設定の誤りとして受けない (32 文字以上の乱数を前提にする)。 */
export const REMOTE_CALLER_TOKEN_MIN_LENGTH = 32;

/**
 * env からトークンを読み、env から消す。空・短すぎる値は未設定として扱う (消すのは同じ)。
 * Windows の env 名は大文字小文字を区別しないので、名前を正規化して全ての写しを消す。
 */
export function takeRemoteCallerTokenFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let token: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== REMOTE_CALLER_TOKEN_ENV) continue;
    const value = env[key]?.trim();
    if (value && value.length >= REMOTE_CALLER_TOKEN_MIN_LENGTH && token === null) token = value;
    delete env[key];
  }
  return token;
}

/** 要求のヘッダーの値が、設定されたトークンと一致するか。どちらかが無ければ false。 */
export function remoteCallerVerified(presented: string | null | undefined, configured: string | null | undefined): boolean {
  const supplied = presented?.trim() ?? "";
  if (!configured || !supplied) return false;
  return secureValuesMatch(configured, supplied);
}
