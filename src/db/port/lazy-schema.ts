/**
 * 初回の利用時に表を用意する (spec/design/db-port.md §8)。
 *
 * 口の上では constructor で DDL を待てないので、 最初の読み書きの前に 1 回だけ流す。 失敗したら
 * 次の呼び出しでやり直す (失敗を覚えたままにしない)。
 *
 * 表の正本は台帳 (SQLite の migration 181・Postgres の baseline。 spec/design/db-port.md §15.7)。 Postgres の口では
 * 何もしない (DDL は SQLite の書き方で、 表は baseline が作る)。 SQLite では、 migration を当てていない DB で repo を
 * 使うテストのために残す (当てた DB では何も変えないことをテストで確かめる)。
 *
 * SRP: 1 回だけ流すことだけ。 DDL の中身は各リポジトリ。
 */

import type { DbQueryable } from "./types.js";

export function lazySchema(db: DbQueryable, ensure: (db: DbQueryable) => Promise<void>): () => Promise<void> {
  if (!createsFirstUseTables(db)) return () => Promise.resolve();
  let ready: Promise<void> | null = null;
  return () => (ready ??= ensure(db).catch((err: unknown) => { ready = null; throw err; }));
}

/** 初回の利用で表を作る口か (SQLite だけ)。 Postgres の表は baseline が作る。 */
export function createsFirstUseTables(db: DbQueryable): boolean {
  return db.kind === "sqlite";
}

/** DDL を 1 文ずつ流す (口の exec は 1 文)。 */
export async function execStatements(db: DbQueryable, statements: readonly string[]): Promise<void> {
  for (const statement of statements) await db.exec(statement);
}
