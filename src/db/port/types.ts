/**
 * 非同期の DB の口の型 (spec/design/db-port.md)。
 *
 * 呼ぶ側は SQL と値だけを渡し、 結果を await する。 中身 (driver) は差し替えられる。 いまは
 * better-sqlite3 (`sqlite-driver.ts`)。 Postgres の driver も同じ形で差し込む (移行の C-7)。
 *
 * SRP: 型だけ。 振る舞いは db-port.ts と transaction-handle.ts。
 */

/** SQL に渡せる値。 真偽値は渡さない (SQLite は 0/1 の整数で持つ。 呼ぶ側で直す)。 */
export type DbValue = string | number | bigint | Buffer | null;
export type DbParams = readonly DbValue[];
export type DbRow = Record<string, unknown>;

/** 1 文を走らせた結果。 `changes` は書き換えた行の数。 */
export interface DbExecResult {
  readonly changes: number;
}

/** DB の種類。 SQL の方言の分かれ目 (表の有無の調べ方など) にだけ使う。 */
export type DbKind = "sqlite" | "postgres";

/**
 * `write` は書き込みのロックを先に取る (SQLite の BEGIN IMMEDIATE)。 `read` は同じスナップショットで
 * 読むだけ (SQLite の BEGIN)。
 */
export type TransactionMode = "write" | "read";

/** 長いトランザクションを作らない決まりの上限 (transaction-handle.ts)。 */
export interface TransactionLimits {
  /** 始めてから終わるまでの上限。 */
  readonly maxDurationMs: number;
  /** DB の操作と操作の間の上限 (DB 以外を待った印)。 */
  readonly maxIdleMs: number;
}

/** query と exec を持つもの (口そのものと、 トランザクションの中の口)。 */
export interface DbQueryable {
  readonly kind: DbKind;
  /** 行の配列を返す。 */
  query<T = DbRow>(sql: string, params?: DbParams): Promise<T[]>;
  /** 1 文を走らせる (DDL・更新・削除)。 */
  exec(sql: string, params?: DbParams): Promise<DbExecResult>;
}

/** トランザクションの中で使う口。 コールバックの外へ持ち出して使うと失敗する。 */
export interface DbTransaction extends DbQueryable {
  readonly mode: TransactionMode;
}

export interface TransactionOptions {
  readonly mode?: TransactionMode;
  /**
   * この 1 回だけの上限。 既定より緩めてよいのは、 サービスを始める前に走る起動時の migration だけ
   * (spec/design/db-port.md §3)。
   */
  readonly limits?: Partial<TransactionLimits>;
}

/** DB の口。 呼ぶ側が触るのはこれだけ。 */
export interface DbPort extends DbQueryable {
  /**
   * `run(tx)` を 1 つのトランザクションで行う。 run が投げたら rollback して投げ直す。 run の中では
   * tx だけを使い、 DB 以外のもの (ネットワーク・ファイル・タイマー) を待たない。
   */
  transaction<T>(run: (tx: DbTransaction) => Promise<T> | T, options?: TransactionOptions): Promise<T>;
  /** 閉じる。 2 回目以降は何もしない。 */
  close(): Promise<void>;
  /** 閉じたか。 */
  readonly closed: boolean;
}

/** driver がトランザクションを始めた接続。 */
export interface DbDriverConnection {
  query(sql: string, params: DbParams): Promise<DbRow[]> | DbRow[];
  exec(sql: string, params: DbParams): Promise<DbExecResult> | DbExecResult;
  commit(): Promise<void> | void;
  rollback(): Promise<void> | void;
  /**
   * driver に固有の決まりを確かめる。 破っていたら TransactionLimitError を投げる。 操作の前と
   * 終わりの確認で呼ばれる (SQLite はイベントループへ戻ったかを見る。 sqlite-driver.ts)。
   */
  verify?(): void;
  /** トランザクションが終わった (commit・rollback の後)。 */
  release?(): void;
}

/** 口の中身。 */
export interface DbDriver {
  readonly kind: DbKind;
  /** true なら、 口が呼び出しを 1 本ずつに並べる (接続が 1 本で、 トランザクションに割り込ませない)。 */
  readonly singleConnection: boolean;
  query(sql: string, params: DbParams): Promise<DbRow[]> | DbRow[];
  exec(sql: string, params: DbParams): Promise<DbExecResult> | DbExecResult;
  begin(mode: TransactionMode): Promise<DbDriverConnection> | DbDriverConnection;
  close(): Promise<void> | void;
}
