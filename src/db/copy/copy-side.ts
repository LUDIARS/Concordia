/**
 * 写す元・写す先の DB ごとの読み書きの形と、 両方で同じ SQL の断片 (spec/feature/db-copy.md)。
 *
 * SQL は口 (spec/design/db-port.md) の `?` の形で書き、 口かトランザクションの口 (`q`) に渡す。 表と列の名前は計画
 * (copy-plan.ts。 台帳を当てた SQLite から作る) から来る。 外からの入力は混ざらない。
 *
 * SRP: 側の形 (interface) と、 主キーの順に頁で読む・まとめて入れる SQL を作ることだけ。
 */

import type { DbParams, DbQueryable, DbValue } from "../port/types.js";
import type { CopyTable } from "./copy-plan.js";
import type { CopyIssue, RowFacts } from "./row-checks.js";

export interface ReadRow {
  readonly row: Record<string, unknown>;
  readonly facts: RowFacts;
}

/** 開いた DB の表と列 (表の名前 → 列の名前)。 */
export type TableShape = ReadonlyMap<string, readonly string[]>;

export interface CopySide {
  readonly kind: "sqlite" | "postgres";
  /** 主キーの順に、 `after` の後ろの行を pageSize まで返す。 */
  readPage(q: DbQueryable, table: CopyTable, after: Record<string, unknown> | null): Promise<ReadRow[]>;
  insertRows(q: DbQueryable, table: CopyTable, rows: readonly Record<string, unknown>[]): Promise<void>;
  /** 写す行を消す (写す先の、 migration が入れた行)。 */
  deleteRows(q: DbQueryable, table: CopyTable): Promise<void>;
  countRows(q: DbQueryable, table: CopyTable): Promise<number>;
  nullPrimaryKeys(q: DbQueryable, table: CopyTable): Promise<number>;
  /** 採番の「次に渡す番号」。 採番の無い表は null。 */
  readCounter(q: DbQueryable, table: CopyTable): Promise<number | null>;
  writeCounter(q: DbQueryable, table: CopyTable, next: number): Promise<void>;
  /** 自分の表を指す外部キーで、 指す先の行が主キーの順で後ろにある行 (入れる順で外部キーを破る)。 */
  selfReferenceIssues(q: DbQueryable, table: CopyTable): Promise<CopyIssue[]>;
  /** 開いた DB の表と列。 */
  describe(q: DbQueryable): Promise<TableShape>;
  /** 採番の状態を写す前に覚え、 写さなかったときに戻す (rollback で戻らない側だけ。 Postgres の sequence)。 */
  readSequenceStates?(q: DbQueryable, tables: readonly CopyTable[]): Promise<unknown>;
  restoreSequenceStates?(q: DbQueryable, states: unknown): Promise<void>;
}

export function quoteIdent(name: string): string {
  return `"${name.replace(/"/g, '""')}"`;
}

/** 写さない鍵を外す条件 (`schema_meta` の台帳の鍵など)。 */
export function excludedKeysClause(table: CopyTable): { sql: string; params: DbValue[] } {
  if (table.excludedKeys.length === 0) return { sql: "", params: [] };
  const [key] = table.primaryKey;
  return {
    sql: `${quoteIdent(key!)} NOT IN (${table.excludedKeys.map(() => "?").join(", ")})`,
    params: [...table.excludedKeys],
  };
}

/** 主キーの順に after の後ろを読む条件。 主キーが NULL の行は読まない (検査が別に数える)。 */
export function pageClause(table: CopyTable, after: Record<string, unknown> | null): { where: string; params: DbValue[]; orderBy: string } {
  const columns = table.primaryKey.map(quoteIdent);
  const conditions = columns.map((column) => `${column} IS NOT NULL`);
  const params: DbValue[] = [];
  const excluded = excludedKeysClause(table);
  if (excluded.sql) {
    conditions.push(excluded.sql);
    params.push(...excluded.params);
  }
  if (after) {
    conditions.push(columns.length === 1
      ? `${columns[0]} > ?`
      : `(${columns.join(", ")}) > (${columns.map(() => "?").join(", ")})`);
    params.push(...table.primaryKey.map((name) => after[name] as DbValue));
  }
  return { where: `WHERE ${conditions.join(" AND ")}`, params, orderBy: `ORDER BY ${columns.join(", ")}` };
}

/** 1 回の INSERT の行数。 引数の数 (SQLite 32766、 Postgres 65535) に収める。 */
function batchRows(table: CopyTable): number {
  return Math.max(1, Math.min(100, Math.floor(30_000 / table.columns.length)));
}

/** 行をまとめて入れる。 `toValue` は driver に渡す値の形に直す。 */
export async function insertInBatches(
  q: DbQueryable,
  table: CopyTable,
  rows: readonly Record<string, unknown>[],
  toValue: (value: unknown) => DbValue,
): Promise<void> {
  const columns = table.columns.map((column) => quoteIdent(column.name)).join(", ");
  const tuple = `(${table.columns.map(() => "?").join(", ")})`;
  const size = batchRows(table);
  for (let start = 0; start < rows.length; start += size) {
    const batch = rows.slice(start, start + size);
    const params: DbParams = batch.flatMap((row) => table.columns.map((column) => toValue(row[column.name] ?? null)));
    await q.exec(`INSERT INTO ${quoteIdent(table.name)} (${columns}) VALUES ${batch.map(() => tuple).join(", ")}`, params);
  }
}

export async function countWhere(q: DbQueryable, table: CopyTable, condition: string, params: DbValue[]): Promise<number> {
  const [row] = await q.query<{ count: number | bigint | string }>(
    `SELECT count(*) AS count FROM ${quoteIdent(table.name)}${condition ? ` WHERE ${condition}` : ""}`,
    params,
  );
  return Number(row?.count ?? 0);
}

export function countRows(q: DbQueryable, table: CopyTable): Promise<number> {
  const excluded = excludedKeysClause(table);
  return countWhere(q, table, excluded.sql, excluded.params);
}

export function nullPrimaryKeys(q: DbQueryable, table: CopyTable): Promise<number> {
  return countWhere(q, table, table.primaryKey.map((name) => `${quoteIdent(name)} IS NULL`).join(" OR "), []);
}

export async function deleteRows(q: DbQueryable, table: CopyTable): Promise<void> {
  const excluded = excludedKeysClause(table);
  await q.exec(`DELETE FROM ${quoteIdent(table.name)}${excluded.sql ? ` WHERE ${excluded.sql}` : ""}`, excluded.params);
}

/** 自分の表を指す 1 列の外部キーで、 指す先が主キーの順で後ろにある行 (主キーが 1 列の表だけ)。 */
export async function selfReferenceIssues(q: DbQueryable, table: CopyTable): Promise<CopyIssue[]> {
  if (table.selfReferences.length === 0 || table.primaryKey.length !== 1) return [];
  const key = quoteIdent(table.primaryKey[0]!);
  const issues: CopyIssue[] = [];
  for (const reference of table.selfReferences) {
    const rows = await q.query<{ key: unknown }>(
      `SELECT child.${key} AS key FROM ${quoteIdent(table.name)} child JOIN ${quoteIdent(table.name)} parent`
      + ` ON parent.${quoteIdent(reference.to)} = child.${quoteIdent(reference.from)} WHERE parent.${key} > child.${key}`,
    );
    for (const row of rows) issues.push({ table: table.name, column: reference.from, primaryKey: String(row.key), code: "self_reference_order" });
  }
  return issues;
}
