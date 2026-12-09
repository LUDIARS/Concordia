/**
 * 同期でも非同期でも返してよい値 (呼ぶ側は必ず await する)。
 *
 * DB を非同期の口へ移す間 (spec/design/db-port.md)、 DB を読む小さな問い合わせの口 (probe・port) の
 * 戻り値に使う。 本番の実装は DB を読むので Promise を返し、 テストの偽物は値をそのまま返してよい。
 */
export type Awaitable<T> = T | Promise<T>;
