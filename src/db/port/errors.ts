/**
 * DB の口が投げるエラー (spec/design/db-port.md §4)。 SQL の失敗 (driver のエラー) とは区別する。
 *
 * SRP: エラーの型だけ。
 */

/** 口の使い方の誤り (トランザクションの中で外側の口を使う、 入れ子、 閉じた口など)。 */
export class DbPortMisuseError extends Error {
  constructor(message: string) {
    super(message);
    this.name = "DbPortMisuseError";
  }
}

/** 長いトランザクションを作らない決まりのどれを破ったか。 */
export type TransactionLimitReason = "duration" | "idle" | "yielded";

/** 決まりを破ったトランザクション。 呼び出し側は rollback 済みの状態でこれを受け取る。 */
export class TransactionLimitError extends Error {
  readonly reason: TransactionLimitReason;
  readonly elapsedMs: number;

  constructor(message: string, { reason, elapsedMs }: { reason: TransactionLimitReason; elapsedMs: number }) {
    super(message);
    this.name = "TransactionLimitError";
    this.reason = reason;
    this.elapsedMs = elapsedMs;
  }
}

/** 終わったトランザクションの口を使った。 */
export class TransactionClosedError extends Error {
  constructor() {
    super("The database transaction has already ended; its handle cannot be used any more.");
    this.name = "TransactionClosedError";
  }
}
