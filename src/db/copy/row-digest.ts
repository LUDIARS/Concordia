/**
 * 行と表のハッシュ (spec/feature/db-copy.md の「件数とハッシュ」)。
 *
 * 写す元と写す先で同じ値になるよう、 列の型から決めた形に正規化してからハッシュを取る。
 * - driver の違い (SQLite の BLOB は Uint8Array、 Postgres の bytea は Buffer) を吸収する。 NULL と空文字は区別する。
 * - JSON の object・配列として読める text は、 鍵を並べ替えた形にしてから取る。 Postgres の jsonb は書き戻すときに鍵の
 *   順番を変える (spec/design/db-port.md §15.1 の残した違い) ので、 写した後の書き込み (二重書き・毎晩の比較) でも
 *   同じ意味の値を同じハッシュにする。
 * - 表のハッシュは、 主キーのバイト順に「主キー + 行のハッシュ」を並べて取る。 並べ方を DB に頼らない (NULL の並ぶ位置・
 *   照合の違いで食い違わない)。
 *
 * 報告に出すのは主キーとハッシュだけで、 値は出さない (移行の設計 §4.6)。
 *
 * SRP: 値の正規化とハッシュ・表どうしの突き合わせだけ。
 */

import { createHash, type Hash } from "node:crypto";

import type { CopyColumnType, CopyTable } from "./copy-plan.js";

const NULL_TAG = Buffer.from([0]);

/** 鍵を並べ替えた JSON の文字。 */
export function canonicalJson(value: unknown): string {
  if (Array.isArray(value)) return `[${value.map(canonicalJson).join(",")}]`;
  if (value !== null && typeof value === "object") {
    const record = value as Record<string, unknown>;
    return `{${Object.keys(record).sort().map((key) => `${JSON.stringify(key)}:${canonicalJson(record[key])}`).join(",")}}`;
  }
  return JSON.stringify(value);
}

/** JSON の object・配列として読める text なら、 正規化した文字を返す。 */
export function normalizedJsonText(text: string): string | null {
  const head = text.trimStart()[0];
  if (head !== "{" && head !== "[") return null;
  try {
    return canonicalJson(JSON.parse(text));
  } catch {
    return null;
  }
}

function updateText(hash: Hash, tag: string, text: string): void {
  hash.update(`${tag}${Buffer.byteLength(text, "utf8")}:`);
  hash.update(text, "utf8");
}

function encodeValue(hash: Hash, type: CopyColumnType, value: unknown): void {
  if (value === null || value === undefined) {
    hash.update(NULL_TAG);
    return;
  }
  if (value instanceof Uint8Array) {
    hash.update(`B${value.byteLength}:`);
    hash.update(value);
    return;
  }
  if (typeof value === "number" || typeof value === "bigint") {
    // 整数と小数を区別する (型の不一致は検査が別に報告する)。 -0 は 0 と同じに。
    const number = Object.is(value, -0) ? 0 : value;
    hash.update(typeof number === "bigint" || Number.isInteger(number) ? `I${number};` : `R${String(number)};`);
    return;
  }
  const text = String(value);
  if (type === "text") {
    const json = normalizedJsonText(text);
    if (json !== null) {
      updateText(hash, "J", json);
      return;
    }
  }
  updateText(hash, "T", text);
}

/** 1 行のハッシュ (SHA-256 の 16 進)。 */
export function rowDigest(table: CopyTable, row: Record<string, unknown>): string {
  const hash = createHash("sha256");
  hash.update(`${table.name}\n`);
  for (const column of table.columns) encodeValue(hash, column.type, row[column.name]);
  return hash.digest("hex");
}

/** 報告に出す主キーの形。 1 列ならその値、 複数列なら値を `/` でつなぐ。 */
export function primaryKeyLabel(table: CopyTable, row: Record<string, unknown>): string {
  return table.primaryKey.map((name) => String(row[name])).join("/");
}

/** 並べ替えと突き合わせに使う主キー (列の値の JSON)。 */
export function primaryKeyId(table: CopyTable, row: Record<string, unknown>): string {
  return JSON.stringify(table.primaryKey.map((name) => {
    const value = row[name];
    return typeof value === "bigint" ? Number(value) : value;
  }));
}

export interface DigestMismatch {
  readonly table: string;
  readonly primaryKey: string;
  readonly code: "missing_in_target" | "unexpected_in_target" | "digest_differs";
  readonly sourceDigest: string | null;
  readonly targetDigest: string | null;
}

/** 表 1 つ分の行のハッシュを集める。 */
export class TableDigest {
  readonly #rows = new Map<string, { label: string; digest: string }>();

  constructor(readonly table: CopyTable) {}

  add(row: Record<string, unknown>): void {
    this.#rows.set(primaryKeyId(this.table, row), { label: primaryKeyLabel(this.table, row), digest: rowDigest(this.table, row) });
  }

  get rows(): number {
    return this.#rows.size;
  }

  entries(): ReadonlyMap<string, { label: string; digest: string }> {
    return this.#rows;
  }

  digest(): string {
    const keys = [...this.#rows.keys()].sort((left, right) => Buffer.compare(Buffer.from(left), Buffer.from(right)));
    const hash = createHash("sha256");
    for (const key of keys) hash.update(`${key}\t${this.#rows.get(key)!.digest}\n`);
    return hash.digest("hex");
  }
}

/** 写す元と写す先の表の突き合わせ。 ずれた行は主キーとハッシュだけで返す。 */
export function compareTableDigests(source: TableDigest, target: TableDigest): DigestMismatch[] {
  const mismatches: DigestMismatch[] = [];
  const targetRows = target.entries();
  for (const [key, entry] of source.entries()) {
    const other = targetRows.get(key);
    if (!other) {
      mismatches.push({ table: source.table.name, primaryKey: entry.label, code: "missing_in_target", sourceDigest: entry.digest, targetDigest: null });
    } else if (other.digest !== entry.digest) {
      mismatches.push({ table: source.table.name, primaryKey: entry.label, code: "digest_differs", sourceDigest: entry.digest, targetDigest: other.digest });
    }
  }
  const sourceRows = source.entries();
  for (const [key, entry] of targetRows) {
    if (!sourceRows.has(key)) {
      mismatches.push({ table: source.table.name, primaryKey: entry.label, code: "unexpected_in_target", sourceDigest: null, targetDigest: entry.digest });
    }
  }
  return mismatches;
}
