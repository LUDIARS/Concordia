/**
 * 委託の同一キー (request_key)。 同じキーの invoke は新しい run を作らず、 既存の run を返す。
 *
 * 呼び出し元が run id を保存して状態を二重に持たなくて済むよう、 run id をキーから決める。
 * キーは呼び出し元の名前空間 (例: `knowledge-flow:<記事>:<段階>:<回>`) で一意にする。
 */

import { createHash } from "node:crypto";

export const REQUEST_KEY_MAX = 200;

/** キーから決まる run id (UUID の形)。 */
export function requestKeyRunId(key: string): string {
  const hex = createHash("sha256").update("delegation-request-key\0" + key).digest("hex");
  // version 8 (独自生成) と RFC 4122 variant を立てて UUID の形にそろえる。
  const variant = ((parseInt(hex[16], 16) & 0x3) | 0x8).toString(16);
  return `${hex.slice(0, 8)}-${hex.slice(8, 12)}-8${hex.slice(13, 16)}-${variant}${hex.slice(17, 20)}-${hex.slice(20, 32)}`;
}
