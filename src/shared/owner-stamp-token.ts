/**
 * 本人の印トークン (owner stamp): 持ち主が端末で直接開いたセッションを Lictor が登録するとき、
 * 本人の端末であることを示す共有秘密。
 *
 * - 受けるのはセッションの新規登録 (`POST /v1/sessions`) で Cc spawn 由来の `launchOrigin` が無い場合だけ。
 *   管理トークンと違い、設定や名簿の更新には効かない。
 * - env `CONCORDIA_OWNER_STAMP` に無ければ受けない (fail-closed。乱数では作らない: Lictor と共有する値のため)。
 * - 32 文字未満は設定誤りとして未設定扱い。
 * - 起動時に 1 度だけ取り出して env から消す (Cc が起動する AI セッションに受け継がせない)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md (なりすましの穴 1)
 */

import { secureValuesMatch } from "./secure-compare.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:47737dd4 */
import augurContract_ce1a2e2a from './owner-stamp-token.contract.js'; /* augur-inject:contract-predicate:0653dd2e */

/** 本人の印トークンを与える env の名前。 */
export const OWNER_STAMP_TOKEN_ENV = "CONCORDIA_OWNER_STAMP";

/** 本人の印トークンを受けるヘッダー。 */
export const OWNER_STAMP_TOKEN_HEADER = "x-concordia-owner-stamp";

/** 短すぎる値は設定の誤りとして受けない (32 文字以上の乱数を前提にする)。 */
export const OWNER_STAMP_TOKEN_MIN_LENGTH = 32;

/**
 * env からトークンを読み、env から消す。空・短すぎる値は未設定として扱う (消すのは同じ)。
 * Windows の env 名は大文字小文字を区別しないので、名前を正規化して全ての写しを消す。
 */
export function takeOwnerStampTokenFromEnv(env: NodeJS.ProcessEnv = process.env): string | null {
  let token: string | null = null;
  for (const key of Object.keys(env)) {
    if (key.toUpperCase() !== OWNER_STAMP_TOKEN_ENV) continue;
    const value = env[key]?.trim();
    if (value && value.length >= OWNER_STAMP_TOKEN_MIN_LENGTH && token === null) token = value;
    delete env[key];
  }
  return token;
}

/** 要求のヘッダーの値が、設定された本人の印トークンと一致するか。どちらかが無ければ false。 */
export function ownerStampVerified(
  presented: string | null | undefined,
  configured: string | null | undefined,
): boolean {
  const supplied = presented?.trim() ?? "";
  if (!configured || configured.length < OWNER_STAMP_TOKEN_MIN_LENGTH || !supplied) return false;
  return secureValuesMatch(configured, supplied);
}
// @ts-expect-error augur-inject
ownerStampVerified = contract(ownerStampVerified, { ...augurContract_ce1a2e2a, contractId: 'session-secret-C-2402', mode: 'observe', sample: 1, where: 'src/shared/owner-stamp-token.ts:41', rule: 'contract-wrap', id: 'ce1a2e2a' }); /* augur-inject:contract-wrap:ce1a2e2a */
