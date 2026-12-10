/**
 * SQLite と Postgres で書き方の違う SQL の断片を、 口の種類 (`db.kind`) から作る (spec/design/db-port.md §15.1)。
 *
 * 口の上の SQL は、 できるだけ両方でそのまま通る書き方にする (`INSERT … ON CONFLICT DO NOTHING`・
 * `IS NOT DISTINCT FROM`・列名を並べた INSERT など)。 どうしても書き方が分かれる所 (JSON の関数・2 引数の
 * MAX・今の時刻・文字の位置) だけ、 ここの関数で断片を作る。 SQLite の断片は前の SQL と同じ意味のまま。
 *
 * Postgres の JSON の列は text のまま持つ (前の SQLite と同じく、 JSON として読めない値も入りうる)。 読むときは
 * 必ず `IS JSON` で確かめてから jsonb に直す (Postgres は AND の左から順に評価するとは限らないので、 呼ぶ側の
 * `json_valid` の確かめに頼らない)。
 *
 * SRP: SQL の断片を作ることだけ。 SQL を走らせるのは呼ぶ側。
 */

import type { DbKind } from "./types.js";

/** `$.a.b` の形の JSON の道筋。 鍵は英数字と `_` だけ (SQL に埋め込むため)。 */
const JSON_PATH = /^\$(\.[A-Za-z0-9_]+)+$/;

function pathKeys(path: string): string[] {
  if (!JSON_PATH.test(path)) throw new Error(`unsupported JSON path: ${path}`);
  return path.slice(2).split(".");
}

/** Postgres の text[] の道筋の文字列 (`{a,b}`)。 */
function postgresPath(path: string): string {
  return `{${pathKeys(path).join(",")}}`;
}

/** JSON の値を書くときの型。 Postgres は `to_jsonb` に型の決まった値を要る。 */
export type JsonValueType = "text" | "bigint" | "double" | "expression";

export interface JsonSetEntry {
  readonly path: string;
  /** 値の SQL (`?`・列・式)。 */
  readonly value: string;
  /** `expression` は型が決まっている式 (列・`LENGTH(x)` など)。 `?` や文字列のリテラルは text か数の型を書く。 */
  readonly type: JsonValueType;
}

export interface SqlDialect {
  readonly kind: DbKind;
  /** JSON として読めるか (述語)。 */
  jsonValid(expr: string): string;
  /**
   * JSON の値。 SQLite は `json_extract` (文字列は文字列・数は数・真偽は 1/0)。 Postgres は文字の値 (数も文字)。
   * 文字列と比べるとき・有無 (`IS NULL`) を見るときに使う。 JSON でなければ NULL。
   */
  jsonText(expr: string, path: string): string;
  /** JSON の数。 数でなければ NULL (SQLite は前と同じ `json_extract`)。 */
  jsonNumber(expr: string, path: string): string;
  /** JSON の真偽を 1/0 で。 真偽でなければ NULL (SQLite は前と同じ `json_extract`)。 */
  jsonBoolean(expr: string, path: string): string;
  /** その道筋に JSON の文字列があるか (述語)。 */
  jsonIsString(expr: string, path: string): string;
  /** その道筋に値があるか (JSON の null も「ある」。 述語)。 */
  jsonHas(expr: string, path: string): string;
  /** 道筋を引数 (`?`) で渡すときの値 (SQLite は `$.a.b`、 Postgres は `{a,b}`)。 */
  jsonPathParam(path: string): string;
  /** 道筋を引数で渡して文字の値を読む (`jsonPathParam` の値を渡す)。 */
  jsonTextAtParam(expr: string, pathParam: string): string;
  /**
   * 値を書き換えた JSON の文字列。 SQLite の `json_set`。 Postgres の `jsonb_set` は途中の object を作らないので、
   * 親がある道筋だけに使う。 expr が JSON でなければ Postgres は NULL を返す (呼ぶ側で JSON を確かめる)。
   */
  jsonSet(expr: string, entries: readonly JsonSetEntry[]): string;
  /** 道筋を消した JSON の文字列。 */
  jsonRemove(expr: string, paths: readonly string[]): string;
  /** 道筋を引数で渡して消す (`count` 個の `?`。 値は `jsonPathParam`)。 */
  jsonRemoveParams(expr: string, count: number): string;
  /**
   * 行ごとの object を並べた JSON の配列の文字列 (集約。 SQLite の `json_group_array(json_object(...))`)。
   * 行が無ければ `[]`。 entries は [鍵, 値の SQL] (鍵は英数字と `_`)。
   */
  jsonGroupArrayObject(entries: readonly (readonly [string, string])[]): string;
  /** JSON の配列 (引数 1 つ、 文字列) の要素を文字で並べる副問い合わせ (列名 value)。 */
  jsonEachText(param?: string): string;
  /** JSON の配列の要素を整数で並べる副問い合わせ (列名 value)。 */
  jsonEachInteger(param?: string): string;
  /**
   * 2 つの値の大きい方 (a・b はそれぞれ 1 度だけ SQL に入る。 `?` を渡してよい)。 SQLite の 2 引数の `MAX` と同じく、 どちらかが NULL なら NULL
   * (Postgres の `GREATEST` は NULL を飛ばすので、 そのままでは意味が変わる)。
   */
  greater(a: string, b: string): string;
  /** 今の UNIX 時刻 (秒、 整数)。 */
  epochSeconds(): string;
  /** 文字の符号の 1 文字 (SQLite の `char(n)`、 Postgres の `chr(n)`)。 */
  charOf(code: number): string;
  /** 文字の位置 (1 から。 無ければ 0)。 SQLite の `instr(haystack, needle)`。 */
  position(haystack: string, needle: string): string;
  /**
   * 払い出す行を読む SELECT の末尾 (行の鍵)。 Postgres は `FOR UPDATE SKIP LOCKED` (別のトランザクションが握った行を
   * 飛ばす)。 SQLite は書き込みのトランザクションが DB 全体を握るので何も足さない。
   */
  forUpdateSkipLocked(): string;
}

function charCode(code: number): number {
  if (!Number.isInteger(code) || code <= 0 || code > 0x10ffff) throw new Error(`unsupported character code: ${code}`);
  return code;
}

const OBJECT_KEY = /^[A-Za-z0-9_]+$/;

/** `'鍵', 値, …` の並び (json_object と jsonb_build_object の引数)。 */
function objectArgs(entries: readonly (readonly [string, string])[]): string {
  if (entries.length === 0) throw new Error("jsonGroupArrayObject needs at least one entry");
  return entries.map(([key, value]) => {
    if (!OBJECT_KEY.test(key)) throw new Error(`unsupported JSON key: ${key}`);
    return `'${key}', ${value}`;
  }).join(", ");
}

const sqlite: SqlDialect = Object.freeze<SqlDialect>({
  kind: "sqlite" as const,
  jsonValid: (expr) => `json_valid(${expr})`,
  jsonText: (expr, path) => {
    pathKeys(path);
    return `json_extract(${expr}, '${path}')`;
  },
  jsonNumber: (expr, path) => sqlite.jsonText(expr, path),
  jsonBoolean: (expr, path) => sqlite.jsonText(expr, path),
  jsonIsString: (expr, path) => {
    pathKeys(path);
    return `(json_type(${expr}, '${path}') = 'text')`;
  },
  jsonHas: (expr, path) => {
    pathKeys(path);
    return `(json_type(${expr}, '${path}') IS NOT NULL)`;
  },
  jsonPathParam: (path) => {
    pathKeys(path);
    return path;
  },
  jsonTextAtParam: (expr, pathParam) => `json_extract(${expr}, ${pathParam})`,
  jsonSet: (expr, entries) => {
    if (entries.length === 0) throw new Error("jsonSet needs at least one entry");
    const args = entries.map((entry) => {
      pathKeys(entry.path);
      return `'${entry.path}', ${entry.value}`;
    });
    return `json_set(${expr}, ${args.join(", ")})`;
  },
  jsonRemove: (expr, paths) => {
    if (paths.length === 0) throw new Error("jsonRemove needs at least one path");
    return `json_remove(${expr}, ${paths.map((path) => {
      pathKeys(path);
      return `'${path}'`;
    }).join(", ")})`;
  },
  jsonRemoveParams: (expr, count) => {
    if (!Number.isInteger(count) || count <= 0) throw new Error("jsonRemoveParams needs at least one path");
    return `json_remove(${expr}, ${Array.from({ length: count }, () => "?").join(", ")})`;
  },
  jsonGroupArrayObject: (entries) => `json_group_array(json_object(${objectArgs(entries)}))`,
  jsonEachText: (param = "?") => `SELECT value FROM json_each(${param})`,
  jsonEachInteger: (param = "?") => `SELECT value FROM json_each(${param})`,
  greater: (a, b) => `MAX(${a}, ${b})`,
  epochSeconds: () => "unixepoch()",
  charOf: (code) => `char(${charCode(code)})`,
  position: (haystack, needle) => `instr(${haystack}, ${needle})`,
  forUpdateSkipLocked: () => "",
});

/** text の式を jsonb にした式。 JSON でなければ NULL。 expr は 2 度書くので、 列か引数を含まない式だけを渡す。 */
function asJsonb(expr: string): string {
  return `(CASE WHEN (${expr}) IS JSON THEN CAST((${expr}) AS jsonb) END)`;
}

function postgresTypedValue(entry: JsonSetEntry): string {
  switch (entry.type) {
    case "text": return `CAST(${entry.value} AS text)`;
    case "bigint": return `CAST(${entry.value} AS bigint)`;
    case "double": return `CAST(${entry.value} AS double precision)`;
    case "expression": return entry.value;
  }
}

/** jsonb の値。 NULL は JSON の null にする (`jsonb_set` は NULL を渡すと全体を NULL にするため。 SQLite の json_set と揃える)。 */
function postgresValue(entry: JsonSetEntry): string {
  return `COALESCE(to_jsonb(${postgresTypedValue(entry)}), 'null'::jsonb)`;
}

const postgres: SqlDialect = Object.freeze<SqlDialect>({
  kind: "postgres" as const,
  jsonValid: (expr) => `((${expr}) IS JSON)`,
  jsonText: (expr, path) => `(${asJsonb(expr)} #>> '${postgresPath(path)}')`,
  jsonNumber: (expr, path) => {
    const node = `(${asJsonb(expr)} #> '${postgresPath(path)}')`;
    return `(CASE WHEN jsonb_typeof(${node}) = 'number' THEN CAST(${node} #>> '{}' AS double precision) END)`;
  },
  jsonBoolean: (expr, path) => {
    const node = `(${asJsonb(expr)} #> '${postgresPath(path)}')`;
    return `(CASE jsonb_typeof(${node}) WHEN 'boolean' THEN (CASE WHEN CAST(${node} AS boolean) THEN 1 ELSE 0 END) END)`;
  },
  jsonIsString: (expr, path) => `(jsonb_typeof(${asJsonb(expr)} #> '${postgresPath(path)}') = 'string')`,
  jsonHas: (expr, path) => `((${asJsonb(expr)} #> '${postgresPath(path)}') IS NOT NULL)`,
  jsonPathParam: postgresPath,
  jsonTextAtParam: (expr, pathParam) => `(${asJsonb(expr)} #>> CAST(${pathParam} AS text[]))`,
  jsonSet: (expr, entries) => {
    if (entries.length === 0) throw new Error("jsonSet needs at least one entry");
    let value = asJsonb(expr);
    for (const entry of entries) value = `jsonb_set(${value}, '${postgresPath(entry.path)}', ${postgresValue(entry)})`;
    return `CAST(${value} AS text)`;
  },
  jsonRemove: (expr, paths) => {
    if (paths.length === 0) throw new Error("jsonRemove needs at least one path");
    return `CAST((${asJsonb(expr)} ${paths.map((path) => `#- '${postgresPath(path)}'`).join(" ")}) AS text)`;
  },
  jsonRemoveParams: (expr, count) => {
    if (!Number.isInteger(count) || count <= 0) throw new Error("jsonRemoveParams needs at least one path");
    return `CAST((${asJsonb(expr)} ${Array.from({ length: count }, () => "#- CAST(? AS text[])").join(" ")}) AS text)`;
  },
  jsonGroupArrayObject: (entries) =>
    `CAST(COALESCE(jsonb_agg(jsonb_build_object(${objectArgs(entries)})), '[]'::jsonb) AS text)`,
  jsonEachText: (param = "?") => `SELECT j.value FROM jsonb_array_elements_text(CAST(${param} AS jsonb)) AS j(value)`,
  jsonEachInteger: (param = "?") =>
    `SELECT CAST(j.value AS bigint) AS value FROM jsonb_array_elements_text(CAST(${param} AS jsonb)) AS j(value)`,
  // 引数をそれぞれ 1 度だけ書く (`?` を 2 度書くと引数が 2 つになるため)。 VALUES の列の型は 2 つの値から決まる。
  greater: (a, b) =>
    `(SELECT CASE WHEN bool_or(g.v IS NULL) THEN NULL ELSE max(g.v) END FROM (VALUES (${a}), (${b})) AS g(v))`,
  epochSeconds: () => "CAST(floor(extract(epoch FROM clock_timestamp())) AS bigint)",
  charOf: (code) => `chr(${charCode(code)})`,
  position: (haystack, needle) => `strpos(${haystack}, ${needle})`,
  forUpdateSkipLocked: () => " FOR UPDATE SKIP LOCKED",
});

/** 口 (か口の種類) の方言。 */
export function dialectOf(db: { readonly kind: DbKind } | DbKind): SqlDialect {
  const kind = typeof db === "string" ? db : db.kind;
  switch (kind) {
    case "sqlite": return sqlite;
    case "postgres": return postgres;
  }
}
