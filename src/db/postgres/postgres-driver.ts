/**
 * DB の口の Postgres 版の driver (spec/design/db-port.md §15.2)。 呼ぶ側はこのファイルを直接使わず、
 * `openDbPort` (src/db/index.ts) と `openSideDb` (src/db/side-store/side-db.ts) が env で Postgres を選んだときに使う。
 *
 * - SQL は SQLite と同じ `?` の位置の引数で受け、 `$n` に置き換えて送る (sql-placeholders.ts)。
 * - 書き込みのトランザクションは READ COMMITTED で始め、 その DB の中で 1 つの助言ロック
 *   (`pg_advisory_xact_lock`) を取ってから進める (`serializeWrites`、 既定)。 C-2〜C-5 で口へ移した
 *   「読んでから書く」処理は SQLite の BEGIN IMMEDIATE (書き手を 1 本にする) を前提にしているので、 Postgres でも
 *   書き手を 1 本ずつ通して同じ意味にする。 正しさを細かいロックで持つ所 (組織キー予算の段の鍵・委託キューの
 *   行のロック) は、 その上で自分のロックも取る (advisory-locks.ts・delegation-repo.ts)。
 * - 読むトランザクションは REPEATABLE READ READ ONLY (1 つのスナップショットで読む)。
 * - driver のエラーはすべて `redactDbError` を通す (DETAIL・HINT・bind した値・SQL を落とす)。
 *
 * SRP: postgres.js で SQL を走らせることと、 トランザクションの始め方だけ。 口の形は db-port.ts。
 */

import type { ReservedSql, Sql } from "postgres";

import { createDbPort, type CreateDbPortOptions } from "../port/db-port.js";
import { redactDbError } from "../port/db-error.js";
import type { DbDriver, DbDriverConnection, DbExecResult, DbParams, DbPort, DbRow, TransactionMode } from "../port/types.js";
import type { PostgresPoolLease } from "./postgres-connection.js";
import { toPostgresPlaceholders } from "./sql-placeholders.js";

const BEGIN_WRITE = "BEGIN ISOLATION LEVEL READ COMMITTED";
const BEGIN_READ = "BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY";
/** 書き手を 1 本にする助言ロック。 鍵は DB ごと (スキーマが違っても同じ DB なら同じ鍵)。 */
export const WRITE_LOCK_SQL = "SELECT pg_advisory_xact_lock(hashtextextended('concordia.state-write', 0))";

async function guarded<T>(operation: () => Promise<T>): Promise<T> {
  try {
    return await operation();
  } catch (error) {
    throw redactDbError(error, "postgres");
  }
}

type Target = Sql | ReservedSql;

function statementsOn(target: Target): Pick<DbDriver, "query" | "exec"> {
  // postgres.js の引数の型は広いので、 口の値 (string・number・bigint・Buffer・null) をそのまま渡す。
  const run = (sql: string, params: DbParams) => target.unsafe(toPostgresPlaceholders(sql), params as never[]);
  return {
    query: (sql: string, params: DbParams) => guarded(async () => Array.from(await run(sql, params)) as DbRow[]),
    exec: (sql: string, params: DbParams) => guarded(async (): Promise<DbExecResult> => ({ changes: (await run(sql, params)).count ?? 0 })),
  };
}

export interface PostgresDriverOptions {
  /** 書き込みのトランザクションを DB の中で 1 本ずつにする (既定 true)。 */
  readonly serializeWrites?: boolean;
}

async function beginOn(sql: Sql, mode: TransactionMode, serializeWrites: boolean): Promise<DbDriverConnection> {
  const connection = await guarded(() => sql.reserve());
  try {
    await connection.unsafe(mode === "write" ? BEGIN_WRITE : BEGIN_READ);
    if (mode === "write" && serializeWrites) await connection.unsafe(WRITE_LOCK_SQL);
  } catch (error) {
    await connection.unsafe("ROLLBACK").catch(() => {
      // BEGIN そのものが失敗したときは rollback する相手が無い。 元のエラーを優先する。
    });
    connection.release();
    throw redactDbError(error, "postgres");
  }
  let released = false;
  const release = (): void => {
    if (released) return;
    released = true;
    connection.release();
  };
  const finish = (statement: string): Promise<void> => guarded(async () => {
    try {
      await connection.unsafe(statement);
    } finally {
      release();
    }
  });
  return {
    ...statementsOn(connection),
    commit: () => finish("COMMIT"),
    rollback: () => (released ? undefined : finish("ROLLBACK")),
    release,
  };
}

/** 借りた接続の束の上の driver。 */
export function createPostgresDriver(pool: PostgresPoolLease, { serializeWrites = true }: PostgresDriverOptions = {}): DbDriver {
  return {
    kind: "postgres",
    // 束から接続を借りるので、 口が呼び出しを 1 本ずつに並べる必要は無い。
    singleConnection: false,
    ...statementsOn(pool.sql),
    begin: (mode) => beginOn(pool.sql, mode, serializeWrites),
    close: () => guarded(() => pool.release()),
  };
}

/** 借りた接続の束に口を付ける。 */
export function createPostgresDbPort(
  pool: PostgresPoolLease,
  options: CreateDbPortOptions & PostgresDriverOptions = {},
): DbPort {
  return createDbPort(createPostgresDriver(pool, options), options);
}
