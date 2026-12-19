/**
 * 本人のウィジェット書き込み用の端末の鍵 (owner_device_keys) のドメイン型・純関数。
 *
 * - 保存は SHA-256 ハッシュ (16 進 64 文字) のみ。平文は発行の応答で 1 回だけ返し、保存・ログ・エラー応答に出さない (CC-UL-INV-13)。
 * - 有効な鍵が 0 本、または未指定・不一致・失効済みの要求はすべて拒否する (fail-closed、CC-UL-INV-11)。
 * - ハッシュ比較は定数時間 (`secureValuesMatch`) で行う。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { createHash, randomBytes, randomUUID } from "node:crypto";
import { secureValuesMatch } from "../shared/secure-compare.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:103d2744 */
import augurContract_dfb51a5b from './device-key-verify.contract.js'; /* augur-inject:contract-predicate:09376826 */
import augurContract_7093715a from './device-key-hash.contract.js'; /* augur-inject:contract-predicate:9559af5c */

/** ブリッジが Concordia の本人の入口 POST へ載せ替えて渡す端末の鍵ヘッダー。 */
export const OWNER_DEVICE_KEY_HEADER = "x-concordia-owner-device";

/** 端末の鍵レコード ID の接頭辞 (公開識別子。秘密値ではない)。 */
export const OWNER_DEVICE_KEY_ID_PREFIX = "odk_";

/** 端末の鍵保存先障害のエラーコード。 */
export const OWNER_DEVICE_KEY_UNAVAILABLE_ERROR = "owner_device_key_unavailable";

/** 連続不一致で持ち主へ警告通知を出す閾値。 */
export const DEFAULT_CONSECUTIVE_MISMATCH_THRESHOLD = 3;

const CONTROL_CHAR_PATTERN = /[\u0000-\u001F\u007F]/;
const MAX_DEVICE_NAME_LENGTH = 80;
const MAX_DEVICE_KEY_LENGTH = 256;

export interface OwnerDeviceKeyRecord {
  readonly id: string;
  readonly name: string;
  readonly key_hash: string;
  readonly issued_at: number;
  readonly revoked_at: number | null;
  readonly last_used_at: number | null;
}

/** 一覧・API 応答に返す公開表現。key_hash も平文も絶対に含めない (CC-UL-INV-13)。 */
export interface OwnerDeviceKeyPublicView {
  readonly id: string;
  readonly name: string;
  readonly issued_at: number;
  readonly revoked_at: number | null;
  readonly last_used_at: number | null;
}

export type DeviceKeyRejectionReason = "no_active_keys" | "missing" | "invalid" | "revoked";

export type DeviceKeyVerificationResult =
  | { readonly ok: true; readonly key: OwnerDeviceKeyPublicView }
  | { readonly ok: false; readonly reason: DeviceKeyRejectionReason };

export class InvalidOwnerDeviceKeyInputError extends Error {
  readonly code = "invalid_owner_device_key_input";

  constructor(message: string) {
    super(message);
    this.name = "InvalidOwnerDeviceKeyInputError";
  }
}

export class OwnerDeviceKeyNotFoundError extends Error {
  readonly code = "owner_device_key_not_found";
  readonly keyId: string;

  constructor(keyId: string) {
    super(`owner device key not found: ${keyId}`);
    this.name = "OwnerDeviceKeyNotFoundError";
    this.keyId = keyId;
  }
}

export class OwnerDeviceKeyUnavailableError extends Error {
  readonly code = OWNER_DEVICE_KEY_UNAVAILABLE_ERROR;

  constructor(message = "owner device key store is unavailable", options?: { cause?: unknown }) {
    super(message, options);
    this.name = "OwnerDeviceKeyUnavailableError";
  }
}

export function normalizeDeviceKeyName(raw: unknown): string {
  if (typeof raw !== "string") {
    throw new InvalidOwnerDeviceKeyInputError("name must be a non-empty string");
  }
  const trimmed = raw.trim();
  if (!trimmed || trimmed.length > MAX_DEVICE_NAME_LENGTH || CONTROL_CHAR_PATTERN.test(trimmed)) {
    throw new InvalidOwnerDeviceKeyInputError(`name must be 1..${MAX_DEVICE_NAME_LENGTH} printable characters`);
  }
  return trimmed;
}

/** 平文の端末の鍵を SHA-256 (16 進 64 文字) に変換する。 */
export function hashOwnerDeviceKey(plaintext: string): string {
  return createHash("sha256").update(plaintext, "utf8").digest("hex");
}
// @ts-expect-error augur-inject
hashOwnerDeviceKey = contract(hashOwnerDeviceKey, { ...augurContract_7093715a, contractId: 'owner-widget-entry-C-2203', mode: 'observe', sample: 1, where: 'src/owner-widget-entry/device-key-domain.ts:95', rule: 'contract-wrap', id: '7093715a' }); /* augur-inject:contract-wrap:7093715a */

export function toPublicDeviceKeyView(record: OwnerDeviceKeyRecord): OwnerDeviceKeyPublicView {
  return {
    id: record.id,
    name: record.name,
    issued_at: record.issued_at,
    revoked_at: record.revoked_at,
    last_used_at: record.last_used_at,
  };
}

/** 端末の鍵 ID を生成する。 */
export function generateOwnerDeviceKeyId(): string {
  return `${OWNER_DEVICE_KEY_ID_PREFIX}${randomUUID().replace(/-/g, "").slice(0, 16)}`;
}

/** 256 bit の乱数から端末の鍵平文 (URL-safe Base64、43 文字) を生成する。 */
export function generateOwnerDeviceKeyPlaintext(): string {
  return randomBytes(32).toString("base64url");
}

/**
 * 提示された端末の鍵を登録済みハッシュ群と照合する純関数。
 *
 * - 有効な鍵が 0 本なら常に `no_active_keys` で拒否する (fail-closed)。
 * - 未指定・空文字・長すぎる値は `missing` / `invalid` で拒否する。
 * - 全行を定数時間比較で走査し、有効な鍵と一致したときだけ許可する。
 * - 失効済みの鍵と一致した場合は `revoked` を返す。
 */
export function evaluateDeviceKeyVerification(
  presented: string | null | undefined,
  keys: readonly OwnerDeviceKeyRecord[],
): DeviceKeyVerificationResult {
  const hasActiveKey = keys.some((row) => row.revoked_at === null);
  if (!hasActiveKey) {
    return { ok: false, reason: "no_active_keys" };
  }
  const supplied = typeof presented === "string" ? presented.trim() : "";
  if (!supplied) {
    return { ok: false, reason: "missing" };
  }
  if (supplied.length > MAX_DEVICE_KEY_LENGTH) {
    return { ok: false, reason: "invalid" };
  }

  const presentedHash = hashOwnerDeviceKey(supplied);
  let matchedActive: OwnerDeviceKeyRecord | null = null;
  let matchedRevoked = false;

  for (const row of keys) {
    if (secureValuesMatch(row.key_hash, presentedHash)) {
      if (row.revoked_at === null) {
        matchedActive = row;
      } else {
        matchedRevoked = true;
      }
    }
  }

  if (matchedActive) {
    return { ok: true, key: toPublicDeviceKeyView(matchedActive) };
  }
  if (matchedRevoked) {
    return { ok: false, reason: "revoked" };
  }
  return { ok: false, reason: "invalid" };
}
// @ts-expect-error augur-inject
evaluateDeviceKeyVerification = contract(evaluateDeviceKeyVerification, { ...augurContract_dfb51a5b, contractId: 'owner-widget-entry-C-2202', mode: 'observe', sample: 1, where: 'src/owner-widget-entry/device-key-domain.ts:127', rule: 'contract-wrap', id: 'dfb51a5b' }); /* augur-inject:contract-wrap:dfb51a5b */
