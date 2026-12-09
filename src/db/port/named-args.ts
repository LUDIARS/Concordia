/**
 * 名前付きの値から、 `?` の順に引数を並べる (spec/design/db-port.md §3)。
 *
 * 口の SQL は `?` だけを使う。 better-sqlite3 の `@name` で書いていた SQL を移すとき、 同じ値を何度も
 * 使う SQL でも引数の並びを読みやすく保つために使う。 名前が値に無ければ投げる (黙って NULL にしない)。
 *
 * SRP: 引数を並べることだけ。
 */

import type { DbValue } from "./types.js";

export function argsOf(values: object, ...names: string[]): DbValue[] {
  const record = values as Record<string, unknown>;
  return names.map((name) => {
    if (!(name in record) || record[name] === undefined) throw new Error(`missing SQL argument: ${name}`);
    return record[name] as DbValue;
  });
}
