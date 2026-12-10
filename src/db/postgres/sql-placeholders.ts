/**
 * 口の上の SQL は SQLite と同じ `?` の位置の引数で書く (spec/design/db-port.md §2)。 Postgres の driver へ渡す前に
 * `$1, $2, …` へ置き換える。 文字列のリテラル ('…')・引用した識別子 ("…")・注釈 (-- と /* *\/)・ドル引用
 * ($tag$…$tag$) の中の `?` は置き換えない。
 *
 * Postgres の jsonb の演算子 `?`・`?|`・`?&` は Concordia の SQL では使わない (位置の引数と見分けられない)。
 *
 * 空の値の並び (`x IN ()`・`x NOT IN ()`) も置き換える。 SQLite は受け付けて「どれにも当たらない」とするが、
 * Postgres は構文の誤りにする。 呼ぶ側は値の数から `?` を並べるので、 0 個のときにこの形になる。 SQLite と同じく
 * 左が NULL でも IN は偽・NOT IN は真になる `= ANY('{}')`・`<> ALL('{}')` にする (`'{}'` は左の型の空の配列)。
 *
 * SRP: 引数の印と空の並びの置き換えだけ。
 */

const cache = new Map<string, string>();
const CACHE_LIMIT = 1024;

function skipQuoted(sql: string, start: number, quote: string): number {
  for (let index = start + 1; index < sql.length; index += 1) {
    if (sql[index] !== quote) continue;
    // 引用符を 2 つ重ねたものは、 引用の中の引用符そのもの。
    if (sql[index + 1] === quote) {
      index += 1;
      continue;
    }
    return index + 1;
  }
  return sql.length;
}

function skipLineComment(sql: string, start: number): number {
  const end = sql.indexOf("\n", start);
  return end < 0 ? sql.length : end + 1;
}

function skipBlockComment(sql: string, start: number): number {
  const end = sql.indexOf("*/", start + 2);
  return end < 0 ? sql.length : end + 2;
}

const DOLLAR_TAG = /^\$([A-Za-z_][A-Za-z0-9_]*)?\$/;
/** 中身の無い括弧。 */
const EMPTY_LIST = /^\(\s*\)/;
/** 直前の `IN` / `NOT IN` (語の境目から)。 */
const MEMBERSHIP = /\s+(NOT\s+)?IN\s*$/i;

function skipDollarQuoted(sql: string, start: number): number | null {
  const match = DOLLAR_TAG.exec(sql.slice(start));
  if (!match) return null;
  const tag = match[0];
  const end = sql.indexOf(tag, start + tag.length);
  return end < 0 ? sql.length : end + tag.length;
}

function translate(sql: string): string {
  let output = "";
  let position = 0;
  let parameter = 0;
  while (position < sql.length) {
    const character = sql[position]!;
    let next: number | null = null;
    if (character === "'" || character === "\"") next = skipQuoted(sql, position, character);
    else if (character === "-" && sql[position + 1] === "-") next = skipLineComment(sql, position);
    else if (character === "/" && sql[position + 1] === "*") next = skipBlockComment(sql, position);
    else if (character === "$") next = skipDollarQuoted(sql, position);
    if (next !== null) {
      output += sql.slice(position, next);
      position = next;
      continue;
    }
    const empty = character === "(" ? EMPTY_LIST.exec(sql.slice(position)) : null;
    const membership = empty ? MEMBERSHIP.exec(output) : null;
    if (empty && membership) {
      output = output.slice(0, membership.index) + (membership[1] ? " <> ALL('{}')" : " = ANY('{}')");
      position += empty[0].length;
      continue;
    }
    if (character === "?") {
      parameter += 1;
      output += `$${parameter}`;
    } else {
      output += character;
    }
    position += 1;
  }
  return output;
}

/** `?` の位置の引数を `$n` にした SQL。 同じ SQL は覚えておく (文はほぼ固定)。 */
export function toPostgresPlaceholders(sql: string): string {
  let translated = cache.get(sql);
  if (translated === undefined) {
    if (cache.size >= CACHE_LIMIT) cache.clear();
    translated = translate(sql);
    cache.set(sql, translated);
  }
  return translated;
}
