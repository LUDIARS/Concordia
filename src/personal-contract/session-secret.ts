/**
 * セッションごとの秘密 (x-concordia-session-secret) と直接端末セッションの本人の印判定。
 *
 * - `POST /v1/sessions` 新規登録時に 32 バイト乱数の秘密 (`session_secret`) を発行し、
 *   応答 JSON に 1 回だけ返す。Concordia 側には SHA-256 ハッシュのみを保護キー
 *   (`session_secret_hash`) として `sessions.metadata` に保存する。
 * - `serializeSession` 等の応答には `session_secret_hash` を含めない (`stripSecretSessionMetadata`)。
 * - セッションとして出す要求 (委託・クラウド投入・タスク作成) では `verifySessionSecret` で
 *   定数時間比較を行う。
 * - Cc spawn 由来の `launchOrigin` が無い直接端末セッションが有効な `x-concordia-owner-stamp` を
 *   添えて登録したときだけ、`launch_origin = "self"` と保護キー `owner_stamp_verified = true` を焼く。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md (なりすましの穴 1・2)
 */

import { createHash, randomBytes } from "node:crypto";
import { secureValuesMatch } from "../shared/secure-compare.js";
import { ownerStampVerified } from "../shared/owner-stamp-token.js";
import type { LaunchOrigin } from "./launch-origin.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:3acd0ed9 */
import augurContract_3346f260 from './session-secret-verify.contract.js'; /* augur-inject:contract-predicate:9d260b08 */
import augurContract_93badfec from './direct-owner-stamp.contract.js'; /* augur-inject:contract-predicate:53da2e8d */

/** セッションごとの秘密を受けるヘッダー。 */
export const SESSION_SECRET_HEADER = "x-concordia-session-secret";

/** セッション秘密の SHA-256 ハッシュを保存する保護 metadata キー (外部書き込み禁止・応答出力禁止)。 */
export const SESSION_SECRET_HASH_METADATA_KEY = "session_secret_hash";

/** 直接端末セッションが本人の印で検証済みであることを示す保護 metadata キー (外部書き込み禁止)。 */
export const OWNER_STAMP_VERIFIED_METADATA_KEY = "owner_stamp_verified";

/** 子プロセスへ絶対に引き継がないためのセッション秘密 env 名 (防御的 strip 対象)。 */
export const SESSION_SECRET_ENV = "CONCORDIA_SESSION_SECRET";

/** 強制 ON 時にセッション秘密の照合へ失敗したときのエラーコード。 */
export const SESSION_SECRET_INVALID_ERROR = "session_secret_invalid";

/** セッション秘密の乱数バイト数 (32 バイト = 64 文字 hex)。 */
export const SESSION_SECRET_BYTES = 32;

const SHA256_HEX_RE = /^[0-9a-f]{64}$/i;

export interface GeneratedSessionSecret {
  readonly plaintext: string;
  readonly hash: string;
}

/** 平文セッション秘密の SHA-256 16 進 64 文字ハッシュを返す。 */
export function hashSessionSecret(plaintext: string): string {
  return createHash("sha256").update(plaintext, "utf8").digest("hex");
}

/** 32 バイト乱数のセッション秘密と、その SHA-256 ハッシュを生成する。 */
export function generateSessionSecret(): GeneratedSessionSecret {
  const plaintext = randomBytes(SESSION_SECRET_BYTES).toString("hex");
  return { plaintext, hash: hashSessionSecret(plaintext) };
}

/** metadata JSON 文字列から保存済みのセッション秘密ハッシュを取り出す。無効なら null。 */
export function readSessionSecretHash(metadata: string | null | undefined): string | null {
  if (typeof metadata !== "string" || !metadata.trim()) return null;
  let parsed: unknown;
  try {
    parsed = JSON.parse(metadata);
  } catch {
    return null;
  }
  if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) return null;
  const raw = (parsed as Record<string, unknown>)[SESSION_SECRET_HASH_METADATA_KEY];
  if (typeof raw !== "string" || !SHA256_HEX_RE.test(raw)) return null;
  return raw.toLowerCase();
}

/**
 * 提示された `x-concordia-session-secret` が、セッション metadata に保存された SHA-256 ハッシュと
 * 定数時間比較で一致するか判定する純関数。未設定・不一致・壊れた metadata は false。
 */
export function verifySessionSecret(
  presented: string | null | undefined,
  metadata: string | null | undefined,
): boolean {
  const supplied = presented?.trim() ?? "";
  if (!supplied) return false;
  const expectedHash = readSessionSecretHash(metadata);
  if (!expectedHash) return false;
  return secureValuesMatch(expectedHash, hashSessionSecret(supplied));
}
// @ts-expect-error augur-inject
verifySessionSecret = contract(verifySessionSecret, { ...augurContract_3346f260, contractId: 'session-secret-C-2401', mode: 'observe', sample: 1, where: 'src/personal-contract/session-secret.ts:76', rule: 'contract-wrap', id: '3346f260' }); /* augur-inject:contract-wrap:3346f260 */

export interface DirectSessionOwnerStampInput {
  readonly claimedLaunchOrigin: LaunchOrigin | null | undefined;
  readonly presentedStamp: string | null | undefined;
  readonly configuredStamp: string | null | undefined;
}

export interface DirectSessionOwnerStampResult {
  readonly launchOrigin: "self";
  readonly ownerStampVerified: true;
}

/**
 * Cc spawn 由来の `claimedLaunchOrigin` が無い直接端末セッションが、有効な本人の印
 * (`x-concordia-owner-stamp`) を添えてきたときだけ `launch_origin = "self"` と
 * `owner_stamp_verified = true` を返す純関数。
 */
export function resolveDirectSessionOwnerStamp(
  input: DirectSessionOwnerStampInput,
): DirectSessionOwnerStampResult | null {
  if (input.claimedLaunchOrigin) return null;
  if (!ownerStampVerified(input.presentedStamp, input.configuredStamp)) return null;
  return { launchOrigin: "self", ownerStampVerified: true };
}
// @ts-expect-error augur-inject
resolveDirectSessionOwnerStamp = contract(resolveDirectSessionOwnerStamp, { ...augurContract_93badfec, contractId: 'session-secret-C-2403', mode: 'observe', sample: 1, where: 'src/personal-contract/session-secret.ts:103', rule: 'contract-wrap', id: '93badfec' }); /* augur-inject:contract-wrap:93badfec */

/**
 * シリアライズ応答の metadata オブジェクトから秘密ハッシュ (`session_secret_hash`) を取り除く。
 * 元のオブジェクトを変更しない。
 */
export function stripSecretSessionMetadata<T>(metadata: T): T {
  if (!metadata || typeof metadata !== "object" || Array.isArray(metadata)) return metadata;
  const record = metadata as Record<string, unknown>;
  if (!(SESSION_SECRET_HASH_METADATA_KEY in record)) return metadata;
  const copy: Record<string, unknown> = {};
  for (const [key, value] of Object.entries(record)) {
    if (key === SESSION_SECRET_HASH_METADATA_KEY) continue;
    copy[key] = value;
  }
  return copy as T;
}
