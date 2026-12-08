/**
 * 事業者へ送る依頼者の仮名の ID (spec §6.5、 持ち主の判断 D14)。
 *
 * - Anthropic の Messages API の `metadata.user_id` と、 OpenAI の Responses API の `safety_identifier` に送る。
 * - 値は依頼者の HMAC (Cc の中の鍵で作ったもの) から、 **別の鍵** で作る HMAC-SHA-256 (16 進 64 文字)。
 *   事業者に残る値から Cc の台帳の依頼者の印を引けないようにするため。 64 文字は `metadata.user_id` (512) と
 *   `safety_identifier` (128) のどちらの上限にも収まる。
 * - 入力は `v1\nvendor-user-id\n<依頼者の HMAC>` に固定する。 形を変えるときは版を上げる。
 * - 鍵は env (`CONCORDIA_ORG_BUDGET_VENDOR_ID_KEY`、 base64 で 32 バイト以上) か鍵ファイル (budget-key-file.ts)。
 *   鍵の値は文字列・JSON に出さない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.5
 */
import { createHmac } from "node:crypto";
import { MIN_HMAC_KEY_BYTES } from "./requester-hmac.js";

export const ORG_BUDGET_VENDOR_ID_KEY_ENV = "CONCORDIA_ORG_BUDGET_VENDOR_ID_KEY";
export const VENDOR_USER_ID_FORMAT = "v1";

const HMAC_HEX = /^[0-9a-f]{64}$/;

export class VendorUserIdKey {
  readonly #key: Buffer;

  constructor(key: Buffer) {
    if (key.length < MIN_HMAC_KEY_BYTES) throw new Error(`vendor user id key is shorter than ${MIN_HMAC_KEY_BYTES} bytes`);
    this.#key = Buffer.from(key);
  }

  /** 依頼者の HMAC から事業者へ送る仮名の ID を作る。 */
  forRequester(requesterHmac: string): string {
    if (!HMAC_HEX.test(requesterHmac)) throw new Error("requester hmac must be 64 hex characters");
    return createHmac("sha256", this.#key).update(`${VENDOR_USER_ID_FORMAT}\nvendor-user-id\n${requesterHmac}`, "utf8").digest("hex");
  }

  toJSON(): string {
    return "VendorUserIdKey";
  }

  toString(): string {
    return "VendorUserIdKey";
  }
}

/** env の値 (base64) を読む。 壊れていれば例外 (文に鍵の値を出さない)。 */
export function parseVendorUserIdKey(raw: string): VendorUserIdKey {
  const encoded = raw.trim();
  if (!/^[A-Za-z0-9+/_-]+={0,2}$/.test(encoded)) throw new Error(`${ORG_BUDGET_VENDOR_ID_KEY_ENV} is malformed`);
  return new VendorUserIdKey(Buffer.from(encoded.replace(/-/g, "+").replace(/_/g, "/"), "base64"));
}
