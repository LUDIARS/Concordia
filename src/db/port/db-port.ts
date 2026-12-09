/**
 * Concordia の DB へ触る非同期の口 (spec/design/db-port.md)。 driver を包み、 次のことを守らせる。
 *
 *   - 1 本の接続を共有する driver では、 呼び出しを 1 本ずつ通す (トランザクションの途中に別の呼び出しの
 *     SQL が割り込まない)
 *   - トランザクションの中で外側の口 (port.query など) を使わせない。 tx を使うこと (単一接続では順番待ちが
 *     自分自身を待って止まり、 複数接続ではトランザクションの外で走ってしまう)
 *   - トランザクションを入れ子にさせない
 *   - 長いトランザクションを作らない (transaction-handle.ts)
 *
 * SRP: 口の形と、 呼び出しの並べ方・トランザクションの始め方と終わり方だけ。 SQL の実行は driver。
 */

import { AsyncLocalStorage } from "node:async_hooks";

import { DbPortMisuseError } from "./errors.js";
import { SerialTurns } from "./serial-turns.js";
import { createTransactionHandle, normalizeTransactionLimits } from "./transaction-handle.js";
import type {
  DbDriver, DbExecResult, DbParams, DbPort, DbQueryable, DbRow, DbTransaction, TransactionLimits, TransactionMode, TransactionOptions,
} from "./types.js";

const TRANSACTION_MODES: ReadonlySet<string> = new Set<TransactionMode>(["write", "read"]);

// いまトランザクションを開いている口。 口をまたいで見る (別の口の中から呼んだ誤りも区別する)。
const transactionScope = new AsyncLocalStorage<object>();

export interface CreateDbPortOptions {
  /** トランザクションの上限 (DEFAULT_TRANSACTION_LIMITS を上書き)。 */
  readonly limits?: Partial<TransactionLimits>;
  /** 時刻 (ms)。 テストで差し替える。 */
  readonly clock?: () => number;
}

/** driver を包んで口にする。 */
export function createDbPort(driver: DbDriver, { limits = {}, clock = Date.now }: CreateDbPortOptions = {}): DbPort {
  const portLimits = normalizeTransactionLimits(limits);
  const turns = driver.singleConnection ? new SerialTurns() : null;
  const owner = {};
  let closed = false;

  const takeTurn = <T>(operation: () => Promise<T> | T): Promise<T> =>
    (turns ? turns.run(operation) : Promise.resolve().then(operation));

  const assertOutsideTransaction = (operation: string): void => {
    if (closed) throw new DbPortMisuseError(`The Concordia database is closed; cannot ${operation}.`);
    if (transactionScope.getStore() === owner) {
      throw new DbPortMisuseError(
        `Cannot ${operation} on the database while a transaction is open;`
        + " use the transaction handle passed to the callback.",
      );
    }
  };

  async function runTransaction<T>(
    run: (tx: DbTransaction) => Promise<T> | T,
    mode: TransactionMode,
    limitsForCall: TransactionLimits,
  ): Promise<T> {
    if (closed) throw new DbPortMisuseError("The Concordia database is closed; cannot open a transaction.");
    const connection = await driver.begin(mode);
    const transaction = createTransactionHandle(connection, { kind: driver.kind, limits: limitsForCall, clock, mode });
    let result: T;
    try {
      result = await transactionScope.run(owner, () => run(transaction.handle));
      transaction.finish();
    } catch (error) {
      transaction.end();
      try {
        await connection.rollback();
      } catch {
        // BEGIN 自体の失敗などで、 もう rollback 済み。 元のエラーを優先する。
      } finally {
        connection.release?.();
      }
      throw error;
    }
    transaction.end();
    try {
      await connection.commit();
    } catch (error) {
      // commit に失敗したトランザクションを開いたまま残さない。
      try {
        await connection.rollback();
      } catch {
        // 元のエラーを優先する。
      }
      throw error;
    } finally {
      connection.release?.();
    }
    return result;
  }

  const port: DbPort = {
    kind: driver.kind,

    get closed() {
      return closed;
    },

    async query<T = DbRow>(sql: string, params: DbParams = []): Promise<T[]> {
      assertOutsideTransaction("query");
      return takeTurn(() => driver.query(sql, params)) as Promise<T[]>;
    },

    async exec(sql: string, params: DbParams = []): Promise<DbExecResult> {
      assertOutsideTransaction("exec");
      return takeTurn(() => driver.exec(sql, params));
    },

    async transaction<T>(run: (tx: DbTransaction) => Promise<T> | T, options: TransactionOptions = {}): Promise<T> {
      if (typeof run !== "function") throw new TypeError("A transaction requires a callback.");
      const mode = options.mode ?? "write";
      if (!TRANSACTION_MODES.has(mode)) throw new TypeError(`Unknown transaction mode '${String(mode)}'.`);
      const limitsForCall = options.limits ? normalizeTransactionLimits({ ...portLimits, ...options.limits }) : portLimits;
      assertOutsideTransaction("open a nested transaction");
      return takeTurn(() => runTransaction(run, mode, limitsForCall));
    },

    async close(): Promise<void> {
      if (closed) return;
      closed = true;
      await takeTurn(() => driver.close());
    },
  };
  return Object.freeze(port);
}

/** 1 行だけ欲しいときの読み方。 無ければ null。 */
export async function queryOne<T = DbRow>(db: DbQueryable, sql: string, params: DbParams = []): Promise<T | null> {
  const rows = await db.query<T>(sql, params);
  return rows[0] ?? null;
}

/** 口そのもの (トランザクションを始められる) か。 トランザクションの中の口なら false。 */
export function isDbPort(db: DbQueryable): db is DbPort {
  return typeof (db as Partial<DbPort>).transaction === "function";
}

/**
 * run を書き込みのトランザクションで行う。 db がすでにトランザクションの中の口なら、 そのまま run を呼ぶ
 * (呼ぶ側のトランザクションに入る)。 repo が口とトランザクションの口のどちらでも受け取れるようにする。
 */
export async function inWriteTransaction<T>(db: DbQueryable, run: (tx: DbQueryable) => Promise<T>): Promise<T> {
  return isDbPort(db) ? db.transaction(run, { mode: "write" }) : run(db);
}
