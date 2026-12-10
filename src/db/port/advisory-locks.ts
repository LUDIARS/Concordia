/**
 * 名前の付いた鍵を決まった順番でロックする入口 (spec/feature/org-key-budget.md §6.3 の「Postgres での排他」)。
 *
 * - Postgres: トランザクションの間だけの助言ロック (`pg_advisory_xact_lock`)。 鍵は接頭辞を付けた文字列の 64 bit の
 *   ハッシュ (`hashtextextended`)。 commit・rollback で外れる。 鍵は文字列の昇順に並べ、 重ねずに取る (2 つの
 *   トランザクションが同じ鍵を逆の順番で待つことが無い)。
 * - SQLite: 書き込みのトランザクション (BEGIN IMMEDIATE) が全部の書き手を 1 本にするので、 何もしない。
 *
 * 1 つのトランザクションの中では、 要る鍵を最初にまとめて取り、 途中で足さない (足すと順番が崩れる)。
 * 読み取りのトランザクションでは取れない (取る意味が無い)。
 *
 * SRP: 鍵を並べてロックすることだけ。 どの鍵を取るかは呼ぶ側。
 */

import type { DbTransaction } from "./types.js";

/** 鍵に付ける接頭辞 (Concordia の助言ロックだと分かるように)。 */
const KEY_PREFIX = "concordia:";

/** 鍵を並べる順 (文字列の昇順、 重ねない)。 */
export function orderedLockKeys(keys: readonly string[]): string[] {
  for (const key of keys) {
    if (typeof key !== "string" || key.length === 0) throw new TypeError("A lock key must be a non-empty string.");
  }
  return [...new Set(keys)].sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
}

/** 鍵を決まった順番でロックする。 書き込みのトランザクションの中でだけ呼ぶ。 */
export async function lockKeysInOrder(tx: DbTransaction, keys: readonly string[]): Promise<void> {
  if (tx.mode !== "write") throw new TypeError("Advisory locks are taken only inside a write transaction.");
  const ordered = orderedLockKeys(keys);
  if (tx.kind === "sqlite") return;
  for (const key of ordered) {
    await tx.query("SELECT pg_advisory_xact_lock(hashtextextended(?, 0)) AS locked", [`${KEY_PREFIX}${key}`]);
  }
}
