/**
 * DB の口の better-sqlite3 版の driver (spec/design/db-port.md §2)。
 *
 * better-sqlite3 は同期の API なので、 1 つの接続をこの口が 1 本ずつ使わせる (`singleConnection`)。
 * プロセスの間の直列化は SQLite のロック (BEGIN IMMEDIATE と busy_timeout) が持つ。
 *
 * 移行の間は、 既存の同期のコード (`currentDb()` を使う repo) と同じ接続を共有する。 その見張りは
 * sqlite-legacy-gate.ts。 既存のコードがまだ要る所へ接続を渡す入口は `legacySqliteDatabase` の 1 つだけに
 * する (C-2〜C-5 で呼ぶ側を口へ移すと、 この入口の呼び出しが減っていく)。
 *
 * SQLite に固有の決まり: 口のトランザクションの操作はすべて同期で終わるので、 正しく書いたトランザクションは
 * イベントループへ戻らない。 マイクロタスクの列を抜けたら、 DB 以外のものを await した印として
 * TransactionLimitError (`yielded`) で止める。 Postgres では往復のたびにイベントループへ戻るので
 * この確かめ方は使えないが、 ここで直したコードはそのまま Postgres でも短いトランザクションになる。
 *
 * SRP: better-sqlite3 で SQL を走らせることと、 SQLite に固有の決まりだけ。 口の形は db-port.ts。
 */

import type Database from "better-sqlite3";

import { createDbPort, type CreateDbPortOptions } from "./db-port.js";
import { TransactionLimitError } from "./errors.js";
import { SqliteLegacyGate, guardLegacyAccess, type RawSqliteAccess } from "./sqlite-legacy-gate.js";
import { operateOnConnection } from "./transaction-handle.js";
import type { DbDriver, DbDriverConnection, DbExecResult, DbParams, DbPort, DbRow, DbTransaction, TransactionMode } from "./types.js";

// 同じ SQL を何度も prepare しない。 SQL はほぼ固定の文なので、 上限は保険。
const STATEMENT_CACHE_LIMIT = 256;

// テストの偽の時計 (vi.useFakeTimers) に差し替えられる前の本物を持つ。 偽の時計の中でも確かめ方を変えない。
const realSetImmediate = globalThis.setImmediate;
const realQueueMicrotask = globalThis.queueMicrotask;
const realNextTick = process.nextTick;

interface SqliteConnectionState {
  readonly database: Database.Database;
  readonly gate: SqliteLegacyGate;
}

// 口 → 接続 (移行の間の橋渡しの入口だけが使う)。
const databasesByPort = new WeakMap<DbPort, Database.Database>();
// トランザクションの接続 → 生の接続と見張り (withSqliteNative だけが使う)。
const connectionStates = new WeakMap<DbDriverConnection, SqliteConnectionState>();

class StatementCache {
  readonly #raw: RawSqliteAccess;
  readonly #statements = new Map<string, Database.Statement>();

  constructor(raw: RawSqliteAccess) {
    this.#raw = raw;
  }

  get(sql: string): Database.Statement {
    let statement = this.#statements.get(sql);
    if (!statement) {
      if (this.#statements.size >= STATEMENT_CACHE_LIMIT) this.#statements.clear();
      statement = this.#raw.prepare(sql);
      this.#statements.set(sql, statement);
    }
    return statement;
  }

  clear(): void {
    this.#statements.clear();
  }
}

function createSqliteDriver(database: Database.Database, raw: RawSqliteAccess, gate: SqliteLegacyGate): DbDriver {
  const statements = new StatementCache(raw);
  const query = (sql: string, params: DbParams): DbRow[] => statements.get(sql).all(...params) as DbRow[];
  const exec = (sql: string, params: DbParams): DbExecResult => {
    const { changes } = statements.get(sql).run(...params);
    return { changes: Number(changes) };
  };

  const beginNow = (mode: TransactionMode): DbDriverConnection => {
    // 書き込みは先に書き込みのロックを取る。 取れない間は busy_timeout の範囲で待つ。
    raw.exec(mode === "write" ? "BEGIN IMMEDIATE" : "BEGIN");
    gate.enterTransaction();
    let yielded = false;
    // BEGIN の直後に nextTick を置くと、最初の await の続きより先に走る。
    // マイクロタスク内で予約すれば、DB の Promise 列の後、満期のタイマーや I/O より前に走る。
    realQueueMicrotask(() => realNextTick(() => { yielded = true; }));
    let released = false;
    const connection: DbDriverConnection = {
      query,
      exec,
      commit: () => raw.exec("COMMIT"),
      rollback: () => {
        if (database.inTransaction) raw.exec("ROLLBACK");
      },
      verify() {
        if (!yielded) return;
        throw new TransactionLimitError(
          "The database transaction yielded to the event loop, so it waited for something other than the database."
          + " Do the other work before or after the transaction.",
          { reason: "yielded", elapsedMs: 0 },
        );
      },
      release() {
        if (released) return;
        released = true;
        gate.leaveTransaction();
      },
    };
    connectionStates.set(connection, { database, gate });
    return connection;
  };

  // BEGIN はイベントループの新しい回 (setImmediate) の頭で出す。 そこではマイクロタスクの列が空なので、
  // トランザクションの間に走るマイクロタスクは、 このトランザクションの続きと、 それが起こしたものだけになる。
  // 先に口の読み取りを await していた別の処理の続きが、 開いたトランザクションの間に同期の repo を呼んで
  // 見張りに止められることが無くなる (spec/design/db-port.md §5)。 正しく書いたトランザクションは DB の操作
  // しか待たないので、 その回のうちに終わる。
  const begin = (mode: TransactionMode): Promise<DbDriverConnection> => new Promise((resolve, reject) => {
    realSetImmediate(() => {
      try {
        resolve(beginNow(mode));
      } catch (error) {
        reject(error);
      }
    });
  });

  return {
    kind: "sqlite",
    singleConnection: true,
    query,
    exec,
    begin,
    close() {
      statements.clear();
      if (database.open) database.close();
    },
  };
}

/**
 * 開いた better-sqlite3 の接続に口を付ける。 接続の pragma とスキーマは呼ぶ側 (src/db/index.ts) が整える。
 * 接続の直接の呼び出しには見張りが付く (sqlite-legacy-gate.ts)。 1 つの接続に口は 1 つ。
 */
export function createSqliteDbPort(database: Database.Database, options: CreateDbPortOptions = {}): DbPort {
  const gate = new SqliteLegacyGate();
  const raw = guardLegacyAccess(database, gate);
  const port = createDbPort(createSqliteDriver(database, raw, gate), options);
  databasesByPort.set(port, database);
  return port;
}

/**
 * 移行の間の橋渡し: 口の向こうの better-sqlite3 の接続を、 まだ同期で書かれた repo へ渡す。
 * 口のトランザクションが開いている間に使うと DbPortMisuseError になる。 SQLite の口でなければ投げる。
 * C-2〜C-5 で呼ぶ側を口へ移したら、 この呼び出しを消す。
 */
export function legacySqliteDatabase(port: DbPort): Database.Database {
  const database = databasesByPort.get(port);
  if (!database) throw new TypeError(`The ${port.kind} database port has no legacy SQLite connection.`);
  return database;
}

/**
 * 口のトランザクションの中で、 生の better-sqlite3 の接続を同期で使う。 使ってよいのは SQLite に固有の
 * 凍結した migration (src/db/schema.ts の `up(db)`) だけ。 操作 1 回として決まりを確かめる。
 */
export function withSqliteNative<R>(tx: DbTransaction, operation: (database: Database.Database) => R): R {
  return operateOnConnection(tx, (connection) => {
    const state = connectionStates.get(connection);
    if (!state) throw new TypeError(`The ${tx.kind} transaction has no native SQLite connection.`);
    const result = state.gate.allowNative(() => operation(state.database));
    if (typeof (result as { then?: unknown } | null)?.then === "function") {
      throw new TypeError("withSqliteNative runs synchronous work only; the native connection cannot be awaited on.");
    }
    return result;
  });
}
