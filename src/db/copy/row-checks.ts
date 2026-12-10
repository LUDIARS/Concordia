/**
 * 写す前の値の検査 (spec/feature/db-copy.md の「型と NUL の報告」)。
 *
 * SQLite は列の型が緩く、 Postgres は text に NUL を入れられない。 写す前に 1 行・1 列ずつ確かめ、 合わない値を
 * 「表・列・主キー・code」だけで報告する (値は出さない。 移行の設計 §4.6)。 1 件でもあれば写さない。
 *
 * 列ごとの事実 (facts) は読む側 (copy-sides) が取る。 SQLite は DB の側で数える (`typeof()`・`CAST(… AS BLOB)` の
 * バイト列。 読んだ値だけでは NUL・壊れた UTF-8・安全な整数を超える整数を見分けられないため):
 *   storage      SQLite の typeof() (`text` / `integer` / `real` / `blob` / `null`)
 *   hasNul       保存されたバイト列に NUL がある
 *   storedBytes  保存されたバイト数 (読んだ文字列の UTF-8 の長さと違えば、 壊れた UTF-8)
 *   tooLarge     JavaScript の安全な整数に収まらない整数 (値は読まずに null で受ける)
 *
 * SRP: 1 行の検査と、 問題の集まりだけ。
 */

import type { CopyColumn, CopyTable } from "./copy-plan.js";
import { primaryKeyLabel } from "./row-digest.js";

export interface ColumnFacts {
  readonly storage: string;
  readonly hasNul?: boolean;
  readonly storedBytes?: number;
  readonly tooLarge?: boolean;
}

export type RowFacts = Readonly<Record<string, ColumnFacts>>;

export interface CopyIssue {
  readonly table: string;
  readonly column: string | null;
  readonly primaryKey: string | null;
  readonly code: string;
}

export const VALUE_ISSUE_CODES = Object.freeze([
  "not_null",
  "type_mismatch",
  "nul_character",
  "invalid_utf8",
  "invalid_unicode",
  "out_of_range",
  "non_canonical_time",
]);

/** 対になっていないサロゲート (Postgres の text は UTF-8 なので、 写すと値が変わる)。 */
function hasLoneSurrogate(value: string): boolean {
  for (let index = 0; index < value.length; index += 1) {
    const code = value.charCodeAt(index);
    if (code >= 0xd800 && code <= 0xdbff) {
      const next = value.charCodeAt(index + 1);
      if (!(next >= 0xdc00 && next <= 0xdfff)) return true;
      index += 1;
    } else if (code >= 0xdc00 && code <= 0xdfff) {
      return true;
    }
  }
  return false;
}

function isCanonicalIso(value: string): boolean {
  const parsed = Date.parse(value);
  return Number.isFinite(parsed) && new Date(parsed).toISOString() === value;
}

function textIssue(value: unknown, fact: ColumnFacts): string | null {
  if (fact.storage !== "text" || typeof value !== "string") return "type_mismatch";
  if (fact.hasNul || value.includes("\u0000")) return "nul_character";
  if (fact.storedBytes !== undefined && fact.storedBytes !== Buffer.byteLength(value, "utf8")) return "invalid_utf8";
  if (hasLoneSurrogate(value)) return "invalid_unicode";
  return null;
}

function columnIssue(column: CopyColumn, value: unknown, fact: ColumnFacts): string | null {
  if (fact.storage === "null") return column.nullable ? null : "not_null";
  switch (column.type) {
    case "text":
      return textIssue(value, fact);
    case "timestamptz":
      // GLab-UnityHub の時刻。 Postgres の timestamptz に直すので、 `toISOString` の形だけを通す (spec/design/db-port.md §12.2)。
      return textIssue(value, fact) ?? (isCanonicalIso(value as string) ? null : "non_canonical_time");
    case "bigint":
      if (fact.storage !== "integer") return "type_mismatch";
      return fact.tooLarge || !Number.isSafeInteger(value) ? "out_of_range" : null;
    case "double":
      return fact.storage === "real" || fact.storage === "integer" ? null : "type_mismatch";
    case "bytea":
      return fact.storage === "blob" ? null : "type_mismatch";
  }
}

/** 1 行の検査。 */
export function checkRow(table: CopyTable, row: Record<string, unknown>, facts: RowFacts): CopyIssue[] {
  const issues: CopyIssue[] = [];
  for (const column of table.columns) {
    const code = columnIssue(column, row[column.name], facts[column.name] ?? { storage: "null" });
    if (code) issues.push({ table: table.name, column: column.name, primaryKey: primaryKeyLabel(table, row), code });
  }
  return issues;
}

/** 読んだ値から事実を作る (Postgres のように型が厳しい側)。 */
export function factsFromValues(table: CopyTable, row: Record<string, unknown>): RowFacts {
  const facts: Record<string, ColumnFacts> = {};
  for (const column of table.columns) {
    const value = row[column.name];
    let storage: string;
    if (value === null || value === undefined) storage = "null";
    else if (typeof value === "string") storage = "text";
    else if (value instanceof Uint8Array) storage = "blob";
    else if (typeof value === "number") storage = Number.isInteger(value) ? "integer" : "real";
    else storage = "unknown";
    facts[column.name] = { storage };
  }
  return facts;
}

export interface IssueSummary {
  readonly total: number;
  readonly byCode: Record<string, number>;
  readonly items: CopyIssue[];
  readonly truncated: boolean;
}

/** 問題の集まり。 件数は全部数え、 一覧は上限まで持つ。 */
export class IssueLog {
  static readonly LIMIT = 100;

  readonly #items: CopyIssue[] = [];
  #total = 0;
  readonly #byCode: Record<string, number> = {};

  add(issues: readonly CopyIssue[]): void {
    for (const issue of issues) {
      this.#total += 1;
      this.#byCode[issue.code] = (this.#byCode[issue.code] ?? 0) + 1;
      if (this.#items.length < IssueLog.LIMIT) this.#items.push(issue);
    }
  }

  get total(): number {
    return this.#total;
  }

  toJSON(): IssueSummary {
    return { total: this.#total, byCode: { ...this.#byCode }, items: [...this.#items], truncated: this.#total > this.#items.length };
  }
}
