/**
 * 写しの道具 (spec/feature/db-copy.md) が写す表と列の一覧を、 保管庫の SQLite の台帳を全部当てた DB から作る。
 *
 * 表と列を手で並べない。 Postgres の baseline と同じ元 (migration を全部当てた in-memory の SQLite) と同じ設定
 * (`baselineOptionsFor`: rowid の列を足す表・列の型の上書き) から作るので、 baseline と写しの道具の表と列がずれない。
 *
 * - 列の型: baseline と同じ決まり (`postgresColumnType`)。 GLab-UnityHub の時刻の列は timestamptz。
 * - 採番 (IDENTITY): 1 列の INTEGER の主キー (rowid の別名) と、 rowid の別名の無い `rowid` の表に足した `rowid` の列。
 *   後者は SQLite の rowid をそのまま写す (並び順を保つ)。 rowid の別名がある表の Postgres の `rowid` は生成列なので写さない。
 * - 表の並び: 外部キーの親を先に (入れる順)。
 * - 写さないもの: 台帳 (`schema_migrations`)、 SQLite の内部の表 (`sqlite_*`)。 `schema_meta` は行として写すが、 台帳の版の鍵と
 *   保存期間の掃除の最後の成功の鍵は写さない (`SCHEMA_META_LOCAL_KEYS`)。 意思決定の記録の表 (`SQLITE_ONLY_TABLES`) は
 *   写す元にあっても写さない (spec/design/db-port.md §15.5)。
 *
 * SRP: 写しの計画 (表・列・主キー・採番・並び) を作ることだけ。 読み書きは copy-sides、 手順は copy-engine。
 */

import type Database from "better-sqlite3";

import { postgresColumnType } from "../postgres/baseline-generator.js";
import { baselineOptionsFor } from "../postgres/baseline-targets.js";
import { legacySqliteDatabase } from "../port/sqlite-driver.js";
import type { DbPort } from "../port/types.js";
import type { CopyStoreName } from "./copy-stores.js";

export type CopyColumnType = "bigint" | "double" | "text" | "bytea" | "timestamptz";

export interface CopyColumn {
  readonly name: string;
  readonly type: CopyColumnType;
  readonly nullable: boolean;
}

export interface CopyTable {
  readonly name: string;
  /** 写す列 (rowid の別名の無い rowid の表は、 先頭に `rowid` の列を含む)。 */
  readonly columns: readonly CopyColumn[];
  readonly primaryKey: readonly string[];
  /** 採番の列。 `autoincrement` は SQLite の AUTOINCREMENT (`sqlite_sequence` で番号を使い回さない)。 */
  readonly identity: { readonly column: string; readonly autoincrement: boolean } | null;
  /** 先頭の `rowid` の列が SQLite の rowid の写しか。 */
  readonly copiesRowid: boolean;
  /** Postgres にだけある列 (rowid の別名の生成列)。 写さず、 形の確かめでは許す。 */
  readonly postgresOnlyColumns: readonly string[];
  /** 自分の表を指す 1 列の外部キー (入れる順の確かめに使う)。 */
  readonly selfReferences: ReadonlyArray<{ readonly from: string; readonly to: string }>;
  /** 写さない行の鍵 (主キーが 1 列の表だけ)。 */
  readonly excludedKeys: readonly string[];
  readonly pageSize: number;
}

export interface CopyPlan {
  readonly store: CopyStoreName;
  /** 外部キーの親が先の並び。 */
  readonly tables: readonly CopyTable[];
  /** 台帳の版 → checksum (写す元の SQLite がこれと同じ版まで当たっていることを求める)。 */
  readonly ledger: ReadonlyMap<number, string>;
}

/** 写す元にあっても写さない表 (意思決定の記録。 Postgres で動くときも手元の SQLite に置く)。 */
export const SQLITE_ONLY_TABLES: readonly string[] = Object.freeze(["blackbox_rules", "blackbox_decisions"]);

/** 写さない台帳の表。 */
export const LEDGER_TABLES: readonly string[] = Object.freeze(["schema_migrations"]);

/**
 * `schema_meta` の写さない鍵。 `version` は台帳の版 (Postgres は自分の台帳で持つ)。 `retention.last_success_at` は
 * 掃除を当てた DB の印で、 写した先では最初の掃除の後にサーバが自分で書く (それまでは掃除をすぐ走らせる)。
 */
export const SCHEMA_META_LOCAL_KEYS: readonly string[] = Object.freeze(["version", "retention.last_success_at"]);

const PAGE_SIZE = 200;

interface ColumnInfo {
  name: string;
  type: string;
  notnull: number;
  pk: number;
  hidden: number;
}

interface ForeignKeyInfo {
  id: number;
  table: string;
  from: string;
  to: string | null;
}

function copyType(postgresType: string, table: string, column: string): CopyColumnType {
  switch (postgresType) {
    case "bigint": return "bigint";
    case "double precision": return "double";
    case "text": return "text";
    case "bytea": return "bytea";
    case "timestamptz": return "timestamptz";
    default: throw new Error(`The copy tool does not know the column type ${table}.${column}: ${postgresType}`);
  }
}

function quote(name: string): string {
  return `"${name.replace(/"/g, '""')}"`;
}

function planTable(db: Database.Database, name: string, createSql: string, store: CopyStoreName): CopyTable & { parents: string[] } {
  const options = baselineOptionsFor(store);
  const info = db.prepare(`PRAGMA table_xinfo(${quote(name)})`).all() as ColumnInfo[];
  const pk = info.filter((column) => column.pk > 0).sort((a, b) => a.pk - b.pk);
  const alias = pk.length === 1 && pk[0]!.type.toUpperCase() === "INTEGER" ? pk[0]!.name : null;
  const rowidTable = (options.rowidTables ?? []).includes(name);
  const copiesRowid = rowidTable && alias === null;
  const columns: CopyColumn[] = info.map((column) => ({
    name: column.name,
    type: copyType(postgresColumnType(name, column, options.columnTypes ?? {}), name, column.name),
    // rowid の別名の主キーは NULL を渡すと SQLite が番号を振る。 写すときは値がある。
    nullable: column.notnull === 0 && column.pk === 0,
  }));
  if (copiesRowid) columns.unshift({ name: "rowid", type: "bigint", nullable: false });
  const identityColumn = alias ?? (copiesRowid ? "rowid" : null);
  const foreignKeys = db.prepare(`PRAGMA foreign_key_list(${quote(name)})`).all() as ForeignKeyInfo[];
  const byId = new Map<number, ForeignKeyInfo[]>();
  for (const key of foreignKeys) byId.set(key.id, [...(byId.get(key.id) ?? []), key]);
  const selfReferences = [...byId.values()]
    .filter((keys) => keys.length === 1 && keys[0]!.table === name)
    .map(([key]) => ({ from: key!.from, to: key!.to ?? pk[0]!.name }));
  return {
    name,
    columns,
    primaryKey: pk.length > 0 ? pk.map((column) => column.name) : copiesRowid ? ["rowid"] : [],
    identity: identityColumn ? { column: identityColumn, autoincrement: /\bAUTOINCREMENT\b/i.test(createSql) } : null,
    copiesRowid,
    postgresOnlyColumns: rowidTable && alias !== null ? ["rowid"] : [],
    selfReferences,
    excludedKeys: name === "schema_meta" ? SCHEMA_META_LOCAL_KEYS : [],
    pageSize: PAGE_SIZE,
    parents: [...new Set(foreignKeys.map((key) => key.table).filter((parent) => parent !== name))],
  };
}

/** 外部キーの親を先に並べる (同じ深さの中は作った順)。 */
function parentsFirst<T extends { name: string; parents: string[] }>(tables: T[]): T[] {
  const byName = new Map(tables.map((table) => [table.name, table]));
  const ordered: T[] = [];
  const state = new Map<string, "visiting" | "done">();
  const visit = (table: T): void => {
    const seen = state.get(table.name);
    if (seen === "done") return;
    if (seen === "visiting") throw new Error(`Foreign keys form a cycle through ${table.name}; the copy tool cannot order it.`);
    state.set(table.name, "visiting");
    for (const parent of table.parents) {
      const next = byName.get(parent);
      if (next) visit(next);
    }
    state.set(table.name, "done");
    ordered.push(table);
  };
  for (const table of tables) visit(table);
  return ordered;
}

/** 台帳を全部当てた SQLite の口 (`openMigratedSqlite(store, ":memory:")`) から計画を作る。 */
export function buildCopyPlan(store: CopyStoreName, canonical: DbPort): CopyPlan {
  const db = legacySqliteDatabase(canonical);
  const rows = db.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' ORDER BY rowid").all() as Array<{ name: string; sql: string }>;
  const tables = rows
    .filter((row) => !LEDGER_TABLES.includes(row.name) && !SQLITE_ONLY_TABLES.includes(row.name))
    .map((row) => planTable(db, row.name, row.sql, store));
  for (const table of tables) {
    if (table.primaryKey.length === 0) throw new Error(`${table.name} has no primary key; the copy tool needs one to compare rows.`);
  }
  const ledger = new Map(
    (db.prepare("SELECT version, checksum FROM schema_migrations ORDER BY version").all() as Array<{ version: number; checksum: string }>)
      .map((row) => [Number(row.version), row.checksum]),
  );
  return {
    store,
    tables: Object.freeze(parentsFirst(tables).map(({ parents: _parents, ...table }) => Object.freeze(table))),
    ledger,
  };
}
