/**
 * 初回の利用時に表を用意する (spec/design/db-port.md §8)。
 *
 * 口の上では constructor で DDL を待てないので、 最初の読み書きの前に 1 回だけ流す。 失敗したら
 * 次の呼び出しでやり直す (失敗を覚えたままにしない)。 表の作り方を migration へ移すのは移行の C-7。
 *
 * SRP: 1 回だけ流すことだけ。 DDL の中身は各リポジトリ。
 */

import type { DbQueryable } from "./types.js";

export function lazySchema(db: DbQueryable, ensure: (db: DbQueryable) => Promise<void>): () => Promise<void> {
  let ready: Promise<void> | null = null;
  return () => (ready ??= ensure(db).catch((err: unknown) => { ready = null; throw err; }));
}

/** DDL を 1 文ずつ流す (口の exec は 1 文)。 */
export async function execStatements(db: DbQueryable, statements: readonly string[]): Promise<void> {
  for (const statement of statements) await db.exec(statement);
}
