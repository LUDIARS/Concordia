/**
 * スキーマを調べる SQL の方言の違いを、 口の上で吸収する (spec/design/db-port.md §6)。
 *
 * SRP: 表の有無を調べることだけ。
 */

import type { DbQueryable } from "./types.js";

/** 表があるか。 初回の利用時に作られる表 (knowledge_search_requests など) の確かめに使う。 */
export async function hasTable(db: DbQueryable, table: string): Promise<boolean> {
  switch (db.kind) {
    case "sqlite": {
      const rows = await db.query(`SELECT 1 AS present FROM sqlite_master WHERE type = 'table' AND name = ?`, [table]);
      return rows.length > 0;
    }
    case "postgres":
      // Postgres の driver を差すとき (移行の C-7) に pg_catalog で書く。 黙って false を返さない。
      throw new Error("hasTable is not implemented for the postgres database port yet.");
  }
}
