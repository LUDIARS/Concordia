/**
 * repo の中で「書き込みのトランザクションで行う」ための入口 (spec/design/db-port.md §8)。
 *
 * repo は口 (DbPort) か、 呼ぶ側が開いたトランザクションの口 (DbTransaction) を受け取る。 口なら書き込みの
 * トランザクションを開き、 書き込みのトランザクションの口ならその中でそのまま行う (入れ子にしない)。
 * 読み取りのトランザクションの中では書けないので投げる。
 *
 * SRP: トランザクションの開き方の振り分けだけ。
 */

import { DbPortMisuseError } from "./errors.js";
import type { DbPort, DbQueryable, DbTransaction } from "./types.js";

function isPort(db: DbQueryable): db is DbPort {
  return typeof (db as Partial<DbPort>).transaction === "function";
}

/** `run(tx)` を書き込みのトランザクションで行う。 run の中では tx だけを使い、 DB 以外のものを待たない。 */
export function inWriteTransaction<T>(db: DbQueryable, run: (tx: DbQueryable) => Promise<T>): Promise<T> {
  if (isPort(db)) return db.transaction((tx) => run(tx), { mode: "write" });
  const mode = (db as Partial<DbTransaction>).mode;
  if (mode !== "write") {
    return Promise.reject(new DbPortMisuseError("A write needs a write transaction; this handle is a read transaction."));
  }
  return run(db);
}
