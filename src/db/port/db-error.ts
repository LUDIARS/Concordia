/**
 * DB のエラーをアプリへ出す唯一の口 (移行の設計 §3.5、 spec/design/db-port.md §15.4)。
 *
 * Postgres のエラーは DETAIL・HINT・WHERE・本文に行の値を引用しうる (一意の制約の `Key (id)=(…)`、 型の変換の
 * `invalid input syntax … "<値>"` など)。 driver のエラーには走らせた SQL と bind した値も付く。 これらをログや
 * HTTP の応答へ流さないため、 Postgres の driver から出るエラーはすべてここで作り直し、 エラーコード (SQLSTATE)・
 * 表名・制約名だけを持つ `ConcordiaDbError` にする。 元のエラーは cause にも残さない (cause をたどると DETAIL と
 * bind した値に届く)。
 *
 * 口を通さずに driver のエラーを外へ出していないことは、 テストで確かめる (postgres の driver を読み込むファイルを
 * 限ること、 作り直したエラーに値が残らないこと)。
 *
 * SRP: エラーを作り直すことだけ。
 */

import type { DbKind } from "./types.js";

/** SQLSTATE (5 文字) か、 接続の失敗などの driver のコード (`ECONNREFUSED` など)。 */
const SAFE_CODE = /^[A-Z0-9_]{1,40}$/;
/** 表名・制約名は Concordia のスキーマの識別子だけ。 引用符や空白を含むものは出さない。 */
const SAFE_IDENTIFIER = /^[a-z_][a-z0-9_]{0,62}$/;

export interface ConcordiaDbErrorFields {
  readonly backend: DbKind;
  readonly code?: string | null;
  readonly table?: string | null;
  readonly constraint?: string | null;
}

/** 作り直した DB のエラー。 値・SQL・bind した値を持たない。 */
export class ConcordiaDbError extends Error {
  readonly backend: DbKind;
  readonly code: string | null;
  readonly table: string | null;
  readonly constraint: string | null;

  constructor({ backend, code = null, table = null, constraint = null }: ConcordiaDbErrorFields) {
    super(describe(backend, code, table, constraint));
    this.name = "ConcordiaDbError";
    this.backend = backend;
    this.code = code;
    this.table = table;
    this.constraint = constraint;
  }
}

function describe(backend: DbKind, code: string | null, table: string | null, constraint: string | null): string {
  const parts = [code ? `code ${code}` : "no error code"];
  if (table) parts.push(`table ${table}`);
  if (constraint) parts.push(`constraint ${constraint}`);
  return `Concordia ${backend} database error (${parts.join(", ")}).`;
}

function safe(value: unknown, pattern: RegExp): string | null {
  return typeof value === "string" && pattern.test(value) ? value : null;
}

/**
 * driver のエラーを、 出してよい項目だけの `ConcordiaDbError` にする。 既に作り直したものはそのまま返す。
 * driver の外で起きた誤り (口の使い方の誤りなど) はここへ渡さないこと。
 */
export function redactDbError(error: unknown, backend: DbKind = "postgres"): ConcordiaDbError {
  if (error instanceof ConcordiaDbError) return error;
  const source = (typeof error === "object" && error !== null ? error : {}) as Record<string, unknown>;
  return new ConcordiaDbError({
    backend,
    code: safe(source.code, SAFE_CODE),
    // postgres.js は表名・制約名を table_name / constraint_name に入れる。
    table: safe(source.table_name ?? source.table, SAFE_IDENTIFIER),
    constraint: safe(source.constraint_name ?? source.constraint, SAFE_IDENTIFIER),
  });
}

