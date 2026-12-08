/**
 * 組織キー予算の 2 つの鍵 (依頼者の HMAC の鍵・事業者へ送る仮名の ID の鍵) を決める (adapter の入口)。
 *
 * - env に値があれば env を使う (`CONCORDIA_ORG_BUDGET_HMAC_KEYS`・`CONCORDIA_ORG_BUDGET_VENDOR_ID_KEY`)。
 *   env の値は起動の先頭で取り出して env から消す (takeOrgBudgetKeyEnv。 子プロセス・AI セッションへ引き継がせない)。
 * - env に無ければ、 Cc のデータ用フォルダの中の鍵ファイル (budget-key-file.ts) を読む。
 * - 鍵ファイルも無いとき:
 *   - 依頼者の HMAC の鍵: まだ一度も鍵を使っていない (DB に鍵の版が無い) ときだけ、 32 バイトの乱数で作る。
 *     使ったことがあるのに鍵ファイルが無い・読めないなら作らず、 鍵が無いまま (依頼者を受けない、 fail-closed) にして
 *     持ち主に知らせる (notice)。 前の鍵の HMAC と照合できないまま別の鍵を作ると、 同じ人を新しい依頼者として数え、
 *     止めた依頼者の印もすり抜けるため。
 *   - 仮名の ID の鍵: 無ければ作る (作り直すと事業者に送る値が変わるだけで、 照合には使わない)。 読めなければ送らない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.5・§10.2
 */
import { loadOrCreateKeyFile, type KeyFileSystem, type KeyProtector } from "./budget-key-file.js";
import { ORG_BUDGET_HMAC_KEYS_ENV, parseHmacKeys, RequesterHmacKeyring } from "./requester-hmac.js";
import { ORG_BUDGET_VENDOR_ID_KEY_ENV, parseVendorUserIdKey, VendorUserIdKey } from "./vendor-user-id.js";

export const REQUESTER_HMAC_KEY_FILE = "requester-hmac";
export const VENDOR_USER_ID_KEY_FILE = "vendor-user-id";

export interface OrgBudgetKeyEnv {
  requesterKeys: string | null;
  vendorUserIdKey: string | null;
}

/** env から 2 つの鍵の値を取り出し、 env から消す。 起動の先頭 (子プロセスを起こす前) で 1 回呼ぶ。 */
export function takeOrgBudgetKeyEnv(env: Record<string, string | undefined>): OrgBudgetKeyEnv {
  const take = (name: string): string | null => {
    const value = env[name]?.trim() || null;
    delete env[name];
    return value;
  };
  return { requesterKeys: take(ORG_BUDGET_HMAC_KEYS_ENV), vendorUserIdKey: take(ORG_BUDGET_VENDOR_ID_KEY_ENV) };
}

export type RequesterKeySource = "env" | "file" | "created" | "missing" | "unreadable" | "invalid";

export interface RequesterKeyResolution {
  keyring: RequesterHmacKeyring | null;
  source: RequesterKeySource;
  /** 持ち主に知らせる文 (鍵の値・パスの中身は含めない)。 知らせることが無ければ null。 */
  notice: string | null;
}

interface FileOptions {
  keyFile: string;
  protector?: KeyProtector;
  fs?: KeyFileSystem;
  log?: { warn(message: string): void };
}

export const REQUESTER_KEY_MISSING_NOTICE =
  "組織キー予算: 依頼者の照合の鍵ファイルが見つかりません。前に使った鍵が無いため、相談の依頼者を受け付けていません (fail-closed)。"
  + "鍵ファイルを戻すか、env (CONCORDIA_ORG_BUDGET_HMAC_KEYS) に前の鍵を入れて再起動してください。";
export const REQUESTER_KEY_UNREADABLE_NOTICE =
  "組織キー予算: 依頼者の照合の鍵ファイルを読めません (壊れている・別のユーザーで暗号化された など)。相談の依頼者を受け付けていません (fail-closed)。"
  + "鍵ファイルは上書きしていません。起動したユーザーと鍵ファイルを確かめてください。";
export const REQUESTER_KEY_INVALID_NOTICE =
  "組織キー予算: env (CONCORDIA_ORG_BUDGET_HMAC_KEYS) の鍵の形が正しくありません。相談の依頼者を受け付けていません (fail-closed)。";

/** 依頼者の HMAC の鍵を決める。 */
export function resolveRequesterKeyring(input: FileOptions & {
  envRaw: string | null;
  /** DB に鍵の版が 1 つでもあるか (もう鍵を使ったことがあるか)。 */
  keyVersionsKnown: boolean;
}): RequesterKeyResolution {
  if (input.envRaw) {
    try {
      return { keyring: new RequesterHmacKeyring(parseHmacKeys(input.envRaw)), source: "env", notice: null };
    } catch {
      return { keyring: null, source: "invalid", notice: REQUESTER_KEY_INVALID_NOTICE };
    }
  }
  const file = loadOrCreateKeyFile({
    path: input.keyFile,
    allowCreate: !input.keyVersionsKnown,
    ...(input.protector ? { protector: input.protector } : {}),
    ...(input.fs ? { fs: input.fs } : {}),
    ...(input.log ? { log: input.log } : {}),
  });
  switch (file.status) {
    case "loaded":
    case "created":
      try {
        return { keyring: new RequesterHmacKeyring(file.keys), source: file.status === "loaded" ? "file" : "created", notice: null };
      } catch {
        return { keyring: null, source: "unreadable", notice: REQUESTER_KEY_UNREADABLE_NOTICE };
      }
    case "missing":
      return { keyring: null, source: "missing", notice: REQUESTER_KEY_MISSING_NOTICE };
    case "unreadable":
      return { keyring: null, source: "unreadable", notice: REQUESTER_KEY_UNREADABLE_NOTICE };
  }
}

export interface VendorKeyResolution {
  key: VendorUserIdKey | null;
  source: "env" | "file" | "created" | "unreadable" | "invalid";
}

/** 事業者へ送る仮名の ID の鍵を決める。 */
export function resolveVendorUserIdKey(input: FileOptions & { envRaw: string | null }): VendorKeyResolution {
  if (input.envRaw) {
    try {
      return { key: parseVendorUserIdKey(input.envRaw), source: "env" };
    } catch {
      return { key: null, source: "invalid" };
    }
  }
  const file = loadOrCreateKeyFile({
    path: input.keyFile,
    allowCreate: true,
    ...(input.protector ? { protector: input.protector } : {}),
    ...(input.fs ? { fs: input.fs } : {}),
    ...(input.log ? { log: input.log } : {}),
  });
  if (file.status !== "loaded" && file.status !== "created") return { key: null, source: "unreadable" };
  try {
    return { key: new VendorUserIdKey(file.keys[file.keys.length - 1]!.key), source: file.status === "loaded" ? "file" : "created" };
  } catch {
    return { key: null, source: "unreadable" };
  }
}
