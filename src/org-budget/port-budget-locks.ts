/**
 * 組織キー予算の段の鍵のロック (spec/feature/org-key-budget.md §6.3 の「Postgres での排他」)。
 *
 * 予約・精算・期限切れ・依頼者の同定・人の行をまとめる/分ける・夜の照合は、 書き込みのトランザクションの頭で、 関わる段の鍵を
 * 文字列の昇順にまとめてロックしてから合計や行を読む。 Postgres では `pg_advisory_xact_lock`、 SQLite では何もしない
 * (BEGIN IMMEDIATE が書き手を 1 本にする)。 段が行を読まないと分からない操作は、 読む → ロック → 読み直す。
 *
 * SRP: 段の鍵からロックの鍵を作って取ることだけ。 どの段を取るかは呼ぶ側 (port-org-budget-store・port-org-budget-admin)。
 */

import { lockKeysInOrder } from "../db/port/advisory-locks.js";
import type { DbTransaction } from "../db/port/types.js";

/** 夜の照合の全体の鍵。 */
export const RECONCILE_LOCK_KEY = "org-budget:reconcile";

/** 段の鍵 (`org:<vendor>` など) のロックの鍵。 */
export function tierLockKey(tierKey: string): string {
  return `org-budget:tier:${tierKey}`;
}

/** 段をまとめてロックする (`extra` は段でない鍵。 照合の全体の鍵など)。 */
export function lockBudgetTiers(tx: DbTransaction, tierKeys: Iterable<string>, extra: readonly string[] = []): Promise<void> {
  return lockKeysInOrder(tx, [...extra, ...[...tierKeys].map(tierLockKey)]);
}
