/**
 * Postgres のスキーマの指紋 (spec/design/db-port.md §15.3)。 pg_catalog から、 口のスキーマ (接続の `current_schema()`)
 * の表・列・制約・索引・trigger・関数・sequence の定義を読み、 並べて SHA-256 にする。
 *
 * migration を当てたときの指紋を台帳 (`schema_fingerprints`) に残し、 開くたびに今の指紋と比べる。 違えば、 台帳の
 * 外で手で変えたスキーマなので開かない (postgres-migrator.ts)。 指紋の表そのものは指紋に含めない。
 *
 * 持ち主・権限・統計は含めない (配備先のロールに依らず同じ値になるように)。 Revisor の R-4 と同じ読み方。
 *
 * SRP: スキーマの形を読んで指紋にすることだけ。
 */

import { createHash } from "node:crypto";

import type { DbQueryable } from "../port/types.js";

/** 指紋を残す表 (指紋に含めない)。 */
export const FINGERPRINT_TABLE = "schema_fingerprints";

const FINGERPRINT_SQL = `
WITH target AS (SELECT oid FROM pg_namespace WHERE nspname = current_schema())
SELECT kind, name, detail FROM (
  SELECT 'table' AS kind, c.relname::text AS name, c.relkind::text AS detail
    FROM pg_class c WHERE c.relnamespace = (SELECT oid FROM target) AND c.relkind IN ('r', 'p')
  UNION ALL
  SELECT 'column', c.relname || '.' || a.attname,
      format_type(a.atttypid, a.atttypmod)
      || ' not_null=' || a.attnotnull::text
      || ' default=' || coalesce(pg_get_expr(d.adbin, d.adrelid), '')
      || ' collation=' || coalesce(co.collname, '')
      || ' identity=' || a.attidentity::text
      || ' generated=' || a.attgenerated::text
    FROM pg_attribute a
    JOIN pg_class c ON c.oid = a.attrelid
    LEFT JOIN pg_attrdef d ON d.adrelid = a.attrelid AND d.adnum = a.attnum
    LEFT JOIN pg_collation co ON co.oid = a.attcollation
    WHERE c.relnamespace = (SELECT oid FROM target) AND c.relkind IN ('r', 'p')
      AND a.attnum > 0 AND NOT a.attisdropped
  UNION ALL
  SELECT 'constraint', c.relname || '.' || con.conname, pg_get_constraintdef(con.oid)
    FROM pg_constraint con JOIN pg_class c ON c.oid = con.conrelid
    WHERE con.connamespace = (SELECT oid FROM target)
  UNION ALL
  SELECT 'index', i.relname::text, pg_get_indexdef(i.oid)
    FROM pg_index x JOIN pg_class i ON i.oid = x.indexrelid
    WHERE i.relnamespace = (SELECT oid FROM target)
  UNION ALL
  SELECT 'trigger', c.relname || '.' || t.tgname, pg_get_triggerdef(t.oid)
    FROM pg_trigger t JOIN pg_class c ON c.oid = t.tgrelid
    WHERE c.relnamespace = (SELECT oid FROM target) AND NOT t.tgisinternal
  UNION ALL
  SELECT 'function', p.proname::text, pg_get_functiondef(p.oid)
    FROM pg_proc p WHERE p.pronamespace = (SELECT oid FROM target)
  UNION ALL
  SELECT 'sequence', c.relname::text,
      format_type(s.seqtypid, NULL) || ' start=' || s.seqstart || ' increment=' || s.seqincrement
      || ' min=' || s.seqmin || ' max=' || s.seqmax || ' cycle=' || s.seqcycle::text
    FROM pg_sequence s JOIN pg_class c ON c.oid = s.seqrelid
    WHERE c.relnamespace = (SELECT oid FROM target)
) AS shape
ORDER BY kind COLLATE "C", name COLLATE "C", detail COLLATE "C"`;

interface ShapeRow {
  kind: string;
  name: string;
  detail: unknown;
}

/** 指紋の表と、 その表に付いたもの (列・制約・索引) か。 */
function isFingerprintTable(name: string): boolean {
  return name === FINGERPRINT_TABLE || name.startsWith(`${FINGERPRINT_TABLE}.`) || name.startsWith(`${FINGERPRINT_TABLE}_`);
}

/** 指紋の元になる行 (並べた順)。 */
export function schemaShapeLines(rows: readonly ShapeRow[]): string[] {
  return rows
    .filter((row) => !isFingerprintTable(row.name))
    .map((row) => `${row.kind}\t${row.name}\t${String(row.detail).replace(/\r\n?/g, "\n")}`);
}

/** 行から指紋 (SHA-256 の 16 進) を作る。 */
export function fingerprintOfShape(lines: readonly string[]): string {
  return createHash("sha256").update(lines.join("\n"), "utf8").digest("hex");
}

/** 口のスキーマの指紋。 Postgres の口でだけ呼ぶ。 */
export async function schemaFingerprint(db: DbQueryable): Promise<string> {
  if (db.kind !== "postgres") throw new TypeError("The schema fingerprint reads the Postgres catalog only.");
  return fingerprintOfShape(schemaShapeLines(await db.query<ShapeRow>(FINGERPRINT_SQL)));
}
