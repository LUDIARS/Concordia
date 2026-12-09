/**
 * 移行の間の橋渡し: 同期の呼び出し (better-sqlite3 を直接使う既存のコード) と、 非同期の口が
 * 同じ接続を使うときの見張り (spec/design/db-port.md §5)。
 *
 * 口のトランザクションは BEGIN IMMEDIATE を接続に張ったまま await を挟む。 その間に既存のコードが
 * 同じ接続へ同期で書くと、 その書き込みは口のトランザクションの中に入り、 口が rollback すると一緒に
 * 消える (既存の `db.transaction()` は SAVEPOINT になって黙って入れ子になる)。 これを黙って起こさない
 * よう、 口のトランザクションが開いている間の直接の呼び出しを DbPortMisuseError で止める。
 *
 * 口のトランザクションが開いていないときは何もしない (既存のコードの動きは変えない。 org-budget の
 * BEGIN IMMEDIATE もそのまま)。
 *
 * SRP: 直接の呼び出しを見張ることだけ。 口の driver は sqlite-driver.ts。
 */

import type Database from "better-sqlite3";

import { DbPortMisuseError } from "./errors.js";

const GUARDED = Symbol.for("concordia.db.port.legacy-guarded");
const STATEMENT_METHODS = ["run", "get", "all", "iterate"] as const;

/** 口のトランザクションが開いているかと、 その中で生の接続を使ってよい区間かを持つ。 */
export class SqliteLegacyGate {
  #transactionOpen = false;
  #nativeDepth = 0;

  enterTransaction(): void {
    this.#transactionOpen = true;
  }

  leaveTransaction(): void {
    this.#transactionOpen = false;
  }

  /** 口のトランザクションの中で、 生の接続を使ってよい区間 (sqlite-driver.ts の withSqliteNative)。 */
  allowNative<R>(operation: () => R): R {
    this.#nativeDepth += 1;
    try {
      return operation();
    } finally {
      this.#nativeDepth -= 1;
    }
  }

  check(operation: string): void {
    if (!this.#transactionOpen || this.#nativeDepth > 0) return;
    throw new DbPortMisuseError(
      `Cannot ${operation} on the raw SQLite connection while a database port transaction is open;`
      + " the statement would run inside that transaction. Move the caller onto the port (use the transaction handle"
      + " inside the callback, or await the port outside it).",
    );
  }
}

/** 口の driver が見張りを通らずに使う、 生の入口。 */
export interface RawSqliteAccess {
  prepare(sql: string): Database.Statement;
  exec(sql: string): void;
}

type Callable = (...args: unknown[]) => unknown;

function defineOwn(target: object, name: string, value: unknown): void {
  Object.defineProperty(target, name, { value, configurable: true, writable: true, enumerable: false });
}

function guardStatement(statement: Database.Statement, gate: SqliteLegacyGate): Database.Statement {
  for (const name of STATEMENT_METHODS) {
    const original = (statement as unknown as Record<string, Callable>)[name];
    defineOwn(statement, name, function guarded(this: unknown, ...args: unknown[]) {
      gate.check(`call statement.${name}()`);
      return original.apply(this, args);
    });
  }
  return statement;
}

/**
 * 接続の prepare・exec・pragma・transaction を見張り付きに差し替え、 口の driver が使う生の入口を返す。
 * 1 つの接続に 1 回だけ (口は接続ごとに 1 つ)。
 */
export function guardLegacyAccess(database: Database.Database, gate: SqliteLegacyGate): RawSqliteAccess {
  const marked = database as unknown as Record<symbol, boolean>;
  if (marked[GUARDED]) {
    throw new DbPortMisuseError("This SQLite connection already has a database port; open one port per connection.");
  }
  const rawPrepare = database.prepare.bind(database) as (sql: string) => Database.Statement;
  const rawExec = database.exec.bind(database);
  const rawPragma = database.pragma.bind(database) as Callable;
  const rawTransaction = database.transaction.bind(database) as (fn: Callable) => unknown;

  defineOwn(database, "prepare", (sql: string) => guardStatement(rawPrepare(sql), gate));
  defineOwn(database, "exec", (sql: string) => {
    gate.check("exec");
    rawExec(sql);
    return database;
  });
  defineOwn(database, "pragma", (...args: unknown[]) => {
    gate.check("run a pragma");
    return rawPragma(...args);
  });
  // better-sqlite3 の transaction は BEGIN を内部で出すので、 中身の最初で確かめる (投げれば rollback される)。
  defineOwn(database, "transaction", (fn: Callable) => rawTransaction(function guarded(this: unknown, ...args: unknown[]) {
    gate.check("run a transaction");
    return fn.apply(this, args);
  }));
  marked[GUARDED] = true;

  return {
    prepare: rawPrepare,
    exec: (sql: string) => {
      rawExec(sql);
    },
  };
}
