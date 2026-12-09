/**
 * トランザクションの中で使う口と、 「長いトランザクションを作らない」決まり (spec/design/db-port.md §3)。
 *
 * 書き込みのトランザクションは、 SQLite では DB ファイル全体の書き込みロックを、 Postgres では行のロックと
 * スナップショットを握る。 Postgres では開いている間 VACUUM が古い版を消せず、 消したはずの本文が残る
 * (log-retention の T8)。 決まりを呼ぶ側の注意に任せず、 この口が時間を測って破る:
 *   - 始めてから `maxDurationMs` を過ぎたら、 次の操作と終わりの確認で失敗させる
 *   - DB の操作と操作の間が `maxIdleMs` を超えたら失敗させる (await で DB 以外を待った印)
 *   - driver に固有の決まり (`DbDriverConnection.verify`) を、 操作の前と終わりの確認で確かめる
 *   - 終わったトランザクションの口を使ったら失敗させる
 * 失敗したトランザクションは呼び出し側 (db-port.ts) が rollback する。
 *
 * SRP: 1 つのトランザクションの時間の決まりだけ。 始め方・終わり方は db-port.ts。
 */

import { TransactionClosedError, TransactionLimitError } from "./errors.js";
import type { DbDriverConnection, DbExecResult, DbKind, DbParams, DbRow, DbTransaction, TransactionLimits, TransactionMode } from "./types.js";

/**
 * 既定の上限。 SQLite (better-sqlite3) は同期の API なので、 トランザクションの間はイベントループが
 * 止まっている。 10 秒はそれだけで障害なので、 これを全体の上限にする。 操作の間の上限は、 行を
 * 解析・組み立てる時間と、 Postgres の往復 (同じマシンの loopback) に余裕を持たせた値。
 */
export const DEFAULT_TRANSACTION_LIMITS: TransactionLimits = Object.freeze({
  maxDurationMs: 10_000,
  maxIdleMs: 2_000,
});

export function normalizeTransactionLimits(limits: Partial<TransactionLimits> = {}): TransactionLimits {
  const merged = { ...DEFAULT_TRANSACTION_LIMITS, ...limits };
  for (const [name, value] of Object.entries(merged)) {
    if (!Number.isFinite(value) || value <= 0) {
      throw new TypeError(`Transaction limit '${name}' must be a positive number.`);
    }
  }
  return Object.freeze(merged);
}

type ConnectionAccess = <R>(operation: (connection: DbDriverConnection) => R) => R;

// トランザクションの口 → その接続へ同期で触る入口。 driver に固有の道具 (SQLite の migration が使う
// 生の接続。 sqlite-driver.ts の withSqliteNative) だけが使う。 決まりの確認は普通の操作と同じに通す。
const connectionAccess = new WeakMap<DbTransaction, ConnectionAccess>();

/**
 * トランザクションの接続へ同期で触る (driver に固有の道具のための入口)。 操作 1 回として決まりを確かめ、
 * 時刻を進める。 この口が作ったトランザクションの口でなければ投げる。
 */
export function operateOnConnection<R>(tx: DbTransaction, operation: (connection: DbDriverConnection) => R): R {
  const access = connectionAccess.get(tx);
  if (!access) throw new TypeError("Not a transaction handle created by the Concordia database port.");
  return access(operation);
}

export interface TransactionHandleControl {
  readonly handle: DbTransaction;
  /** 呼ぶ側の処理が終わった直後に呼ぶ。 決まりを破っていたら投げる (commit しない)。 */
  finish(): void;
  /** 口を閉じる。 以後の操作は TransactionClosedError。 */
  end(): void;
}

/**
 * トランザクション 1 つ分の口を作る。 `connection` は driver がトランザクションを始めた接続。
 */
export function createTransactionHandle(
  connection: DbDriverConnection,
  { kind, limits, clock, mode }: { kind: DbKind; limits: TransactionLimits; clock: () => number; mode: TransactionMode },
): TransactionHandleControl {
  const startedAt = clock();
  let lastActivityAt = startedAt;
  let ended = false;

  const check = (): void => {
    if (ended) throw new TransactionClosedError();
    connection.verify?.();
    const now = clock();
    const elapsedMs = now - startedAt;
    if (elapsedMs > limits.maxDurationMs) {
      throw new TransactionLimitError(
        `The database transaction ran for ${elapsedMs}ms, over the ${limits.maxDurationMs}ms limit.`
        + " Split the work into smaller transactions.",
        { reason: "duration", elapsedMs },
      );
    }
    const idleMs = now - lastActivityAt;
    if (idleMs > limits.maxIdleMs) {
      throw new TransactionLimitError(
        `The database transaction waited ${idleMs}ms between operations, over the ${limits.maxIdleMs}ms limit.`
        + " Do not wait for anything but the database inside a transaction.",
        { reason: "idle", elapsedMs },
      );
    }
  };

  async function operate<R>(operation: () => Promise<R> | R): Promise<R> {
    check();
    try {
      return await operation();
    } finally {
      lastActivityAt = clock();
    }
  }

  const handle: DbTransaction = Object.freeze({
    kind,
    mode,
    query: <T = DbRow>(sql: string, params: DbParams = []) =>
      operate(() => connection.query(sql, params)) as Promise<T[]>,
    exec: (sql: string, params: DbParams = []): Promise<DbExecResult> =>
      operate(() => connection.exec(sql, params)),
  });
  connectionAccess.set(handle, <R>(operation: (target: DbDriverConnection) => R): R => {
    check();
    try {
      return operation(connection);
    } finally {
      lastActivityAt = clock();
    }
  });

  return {
    handle,
    finish: check,
    end() {
      ended = true;
    },
  };
}
