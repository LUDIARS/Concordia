/**
 * 写しの道具の SQLite の側 (spec/feature/db-copy.md)。
 *
 * - 値と一緒に、 型の緩さと NUL の事実を DB の側で取る (`typeof()`・`CAST(… AS BLOB)` のバイト列・安全な整数を超える整数)。
 * - 採番: rowid の別名の列 (または rowid) の最大と、 AUTOINCREMENT の表は `sqlite_sequence` の値の大きい方 + 1 が次の番号。
 *   写す先の SQLite では、 AUTOINCREMENT の表だけ `sqlite_sequence` に書く (ほかの表は SQLite が最大 + 1 から振る)。
 * - 写す元の確かめ: 台帳の版と checksum、 外部キーの破れ (`PRAGMA foreign_key_check`)。
 *
 * SRP: SQLite に固有の読み書きだけ。
 */

import type { DbQueryable, DbValue } from "../port/types.js";
import type { CopyTable } from "./copy-plan.js";
import {
  countRows,
  deleteRows,
  insertInBatches,
  nullPrimaryKeys,
  pageClause,
  quoteIdent,
  selfReferenceIssues,
  type CopySide,
  type ReadRow,
} from "./copy-side.js";
import type { ColumnFacts, CopyIssue } from "./row-checks.js";

const MAX_SAFE = Number.MAX_SAFE_INTEGER;

function selectList(table: CopyTable): string {
  return table.columns.flatMap(({ name, type }) => {
    const column = name === "rowid" && table.copiesRowid ? "rowid" : quoteIdent(name);
    const facts = [`typeof(${column}) AS ${quoteIdent(`${name}__storage`)}`];
    if (type === "text" || type === "timestamptz") {
      facts.push(`instr(CAST(${column} AS BLOB), X'00') > 0 AS ${quoteIdent(`${name}__nul`)}`);
      facts.push(`length(CAST(${column} AS BLOB)) AS ${quoteIdent(`${name}__bytes`)}`);
    }
    if (type === "bigint") {
      const tooLarge = `(typeof(${column}) = 'integer' AND (${column} > ${MAX_SAFE} OR ${column} < -${MAX_SAFE}))`;
      facts.push(`${tooLarge} AS ${quoteIdent(`${name}__large`)}`);
      return [`CASE WHEN ${tooLarge} THEN NULL ELSE ${column} END AS ${quoteIdent(name)}`, ...facts];
    }
    return [`${column} AS ${quoteIdent(name)}`, ...facts];
  }).join(", ");
}

function toRow(table: CopyTable, raw: Record<string, unknown>): ReadRow {
  const row: Record<string, unknown> = {};
  const facts: Record<string, ColumnFacts> = {};
  for (const { name, type } of table.columns) {
    let value = raw[name];
    if (value instanceof Uint8Array && !Buffer.isBuffer(value)) value = Buffer.from(value.buffer, value.byteOffset, value.byteLength);
    row[name] = value;
    const storage = String(raw[`${name}__storage`]);
    facts[name] = {
      storage,
      ...((type === "text" || type === "timestamptz") && storage === "text"
        ? { hasNul: Boolean(raw[`${name}__nul`]), storedBytes: Number(raw[`${name}__bytes`]) }
        : {}),
      ...(type === "bigint" ? { tooLarge: Boolean(raw[`${name}__large`]) } : {}),
    };
  }
  return { row, facts };
}

function toValue(value: unknown): DbValue {
  if (value instanceof Uint8Array && !Buffer.isBuffer(value)) return Buffer.from(value.buffer, value.byteOffset, value.byteLength);
  return value as DbValue;
}

async function sequenceValue(q: DbQueryable, table: CopyTable): Promise<number> {
  // sqlite_sequence は AUTOINCREMENT の表を作ったときにだけできる。
  const present = await q.query("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'sqlite_sequence'");
  if (present.length === 0) return 0;
  const rows = await q.query<{ seq: number }>("SELECT seq FROM sqlite_sequence WHERE name = ?", [table.name]);
  return rows.length > 0 ? Number(rows[0]!.seq) : 0;
}

export const SQLITE_COPY_SIDE: CopySide = {
  kind: "sqlite",
  async readPage(q, table, after) {
    const { where, params, orderBy } = pageClause(table, after);
    const rows = await q.query(`SELECT ${selectList(table)} FROM ${quoteIdent(table.name)} ${where} ${orderBy} LIMIT ${table.pageSize}`, params);
    return rows.map((raw) => toRow(table, raw));
  },
  insertRows: (q, table, rows) => insertInBatches(q, table, rows, toValue),
  deleteRows,
  countRows,
  nullPrimaryKeys,
  async readCounter(q, table) {
    if (!table.identity) return null;
    const column = table.identity.column === "rowid" && table.copiesRowid ? "rowid" : quoteIdent(table.identity.column);
    const [row] = await q.query<{ top: number | null }>(`SELECT max(${column}) AS top FROM ${quoteIdent(table.name)}`);
    const top = row?.top === null || row?.top === undefined ? 0 : Number(row.top);
    const used = table.identity.autoincrement ? Math.max(top, await sequenceValue(q, table)) : top;
    return used + 1;
  },
  async writeCounter(q, table, next) {
    // AUTOINCREMENT の表だけ、 使った番号を覚える (番号を使い回さない)。 ほかは SQLite が最大 + 1 から振る。
    if (!table.identity?.autoincrement) return;
    const result = await q.exec("UPDATE sqlite_sequence SET seq = ? WHERE name = ?", [next - 1, table.name]);
    if (result.changes === 0) await q.exec("INSERT INTO sqlite_sequence (name, seq) VALUES (?, ?)", [table.name, next - 1]);
  },
  selfReferenceIssues,
  async describe(q) {
    const tables = await q.query<{ name: string }>("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' ORDER BY name");
    const shape = new Map<string, string[]>();
    for (const { name } of tables) {
      const columns = await q.query<{ name: string }>(`PRAGMA table_info(${quoteIdent(name)})`);
      shape.set(name, columns.map((column) => column.name));
    }
    return shape;
  },
};

/** 写す元の SQLite の台帳 (版 → checksum)。 台帳が無ければ空。 */
export async function readSqliteLedger(q: DbQueryable): Promise<Map<number, string>> {
  const present = await q.query("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'schema_migrations'");
  if (present.length === 0) return new Map();
  const rows = await q.query<{ version: number; checksum: string }>("SELECT version, checksum FROM schema_migrations ORDER BY version");
  return new Map(rows.map((row) => [Number(row.version), String(row.checksum)]));
}

/** 外部キーの破れ (表と rowid だけで返す)。 */
export async function sqliteForeignKeyIssues(q: DbQueryable, tables: readonly CopyTable[]): Promise<CopyIssue[]> {
  const names = new Set(tables.map((table) => table.name));
  const rows = await q.query<{ table: string; rowid: number | null }>("PRAGMA foreign_key_check");
  return rows
    .filter((row) => names.has(row.table))
    .map((row) => ({ table: row.table, column: null, primaryKey: row.rowid === null ? null : `rowid:${row.rowid}`, code: "foreign_key_violation" }));
}
