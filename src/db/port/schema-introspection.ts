/**
 * スキーマを調べる SQL の方言の違いを、 口の上で吸収する (spec/design/db-port.md §6)。
 *
 * Postgres は接続の search_path の先頭のスキーマ (`current_schema()`) を見る。 本体の DB と別の保管庫
 * (別スキーマ) は、 それぞれの口でそれぞれのスキーマを見る。
 *
 * SRP: 表と列の有無を調べることだけ。
 */

import type { DbQueryable } from "./types.js";

const TABLE_NAME = /^[A-Za-z_][A-Za-z0-9_]*$/;

/** 表があるか。 初回の利用時に作られる表 (knowledge_search_requests など) の確かめに使う。 */
export async function hasTable(db: DbQueryable, table: string): Promise<boolean> {
  switch (db.kind) {
    case "sqlite": {
      const rows = await db.query(`SELECT 1 AS present FROM sqlite_master WHERE type = 'table' AND name = ?`, [table]);
      return rows.length > 0;
    }
    case "postgres": {
      const rows = await db.query(
        `SELECT 1 AS present FROM pg_catalog.pg_tables WHERE schemaname = current_schema() AND tablename = ?`, [table]);
      return rows.length > 0;
    }
  }
}

/** 表の列名。 */
export async function columnNames(db: DbQueryable, table: string): Promise<Set<string>> {
  if (!TABLE_NAME.test(table)) throw new Error(`invalid table name: ${table}`);
  switch (db.kind) {
    case "sqlite": {
      const rows = await db.query<{ name: string }>(`PRAGMA table_info(${table})`);
      return new Set(rows.map((row) => row.name));
    }
    case "postgres": {
      const rows = await db.query<{ name: string }>(
        `SELECT column_name AS name FROM information_schema.columns WHERE table_schema = current_schema() AND table_name = ?`,
        [table]);
      return new Set(rows.map((row) => row.name));
    }
  }
}
