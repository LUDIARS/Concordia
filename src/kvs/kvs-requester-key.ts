/**
 * KVS に置く人ごとのキーの HMAC (spec/feature/kvs-signals.md の SPEC-CC-KVS-RATE-LIMIT、 移行の設計 §2.1 の 3・§4.2)。
 *
 * - KVS には生の platform ID を置かない。 相談の依頼者のキーは、 管制ごとの鍵で作った HMAC-SHA-256 (16 進 64 文字) にする。
 * - 入力は `v1\nkvs-requester\n<platform>\n<ID>` に固定する (形を変えるときは版を上げる)。 ID は受付が確かめた形
 *   (組織キー予算の requester-hmac.ts の isValidRequesterId) のものだけ。
 * - 鍵は組織キー予算の鍵とは別にする (KVS の写しから予算の台帳の依頼者の印を引けないように)。 扱いは組織キー予算の
 *   事業者へ送る仮名の ID の鍵 (vendor-user-id.ts) に揃える: env `CONCORDIA_KVS_HMAC_KEY` (`<base64>`、 32 バイト以上。
 *   入口で env から外して預かる。 src/db/process-credentials.ts) があれば使い、 無ければ Cc のデータ用フォルダの鍵ファイル
 *   (`org-budget-keys/kvs-requester.key`。 DPAPI と ACL。 budget-key-file.ts) を読み、 無ければ作る。 作り直すと KVS の印が
 *   読めなくなるだけ (KVS は早く断るのにだけ使い、 正本は DB) なので、 作ってよい。 読めなければ KVS の印を使わない。
 * - 鍵の値は文字列・JSON・ログ・例外の文に出さない。
 *
 * SRP: 鍵を決めることと、 依頼者の ID から KVS のキーの HMAC を作ることだけ。
 */
import { createHmac } from "node:crypto";
import { dirname } from "node:path";
import { KVS_HMAC_KEY_ENV, processCredential } from "../db/process-credentials.js";
import { loadOrCreateKeyFile, orgBudgetKeyFilePath, type KeyFileSystem, type KeyProtector } from "../org-budget/budget-key-file.js";
import { isValidRequesterId, MIN_HMAC_KEY_BYTES, type RequesterPlatform } from "../org-budget/requester-hmac.js";

export const KVS_REQUESTER_HMAC_FORMAT = "v1";
export const KVS_REQUESTER_KEY_FILE = "kvs-requester";

export class KvsRequesterKey {
  readonly #key: Buffer;

  constructor(key: Buffer) {
    if (key.length < MIN_HMAC_KEY_BYTES) throw new Error(`kvs requester key is shorter than ${MIN_HMAC_KEY_BYTES} bytes`);
    this.#key = Buffer.from(key);
  }

  /** 依頼者の ID から KVS のキーの HMAC を作る。 受付の ID の形でなければ null (KVS の印を使わない)。 */
  forRequester(platform: RequesterPlatform, id: string): string | null {
    if (!isValidRequesterId(platform, id)) return null;
    return createHmac("sha256", this.#key).update(`${KVS_REQUESTER_HMAC_FORMAT}\nkvs-requester\n${platform}\n${id}`, "utf8").digest("hex");
  }

  toJSON(): string {
    return "KvsRequesterKey";
  }

  toString(): string {
    return "KvsRequesterKey";
  }
}

/** env の値 (base64) を読む。 壊れていれば例外 (文に鍵の値を出さない)。 */
export function parseKvsRequesterKey(raw: string): KvsRequesterKey {
  const encoded = raw.trim();
  if (!/^[A-Za-z0-9+/_-]+={0,2}$/.test(encoded)) throw new Error(`${KVS_HMAC_KEY_ENV} is malformed`);
  return new KvsRequesterKey(Buffer.from(encoded.replace(/-/g, "+").replace(/_/g, "/"), "base64"));
}

export interface KvsRequesterKeyResolution {
  key: KvsRequesterKey | null;
  source: "env" | "file" | "created" | "unreadable" | "invalid";
}

/** 鍵を決める (env → 鍵ファイル → 作る)。 */
export function resolveKvsRequesterKey(input: {
  dbPath: string;
  env?: NodeJS.ProcessEnv;
  protector?: KeyProtector;
  fs?: KeyFileSystem;
  log?: { warn(message: string): void };
}): KvsRequesterKeyResolution {
  const raw = processCredential(KVS_HMAC_KEY_ENV, input.env ?? process.env);
  if (raw) {
    try {
      return { key: parseKvsRequesterKey(raw), source: "env" };
    } catch {
      return { key: null, source: "invalid" };
    }
  }
  const file = loadOrCreateKeyFile({
    path: orgBudgetKeyFilePath(dirname(input.dbPath), KVS_REQUESTER_KEY_FILE),
    allowCreate: true,
    ...(input.protector ? { protector: input.protector } : {}),
    ...(input.fs ? { fs: input.fs } : {}),
    ...(input.log ? { log: input.log } : {}),
  });
  if (file.status !== "loaded" && file.status !== "created") return { key: null, source: "unreadable" };
  try {
    return { key: new KvsRequesterKey(file.keys[file.keys.length - 1]!.key), source: file.status === "loaded" ? "file" : "created" };
  } catch {
    return { key: null, source: "unreadable" };
  }
}
