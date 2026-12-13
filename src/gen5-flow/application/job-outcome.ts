/**
 * 送り手のジョブ 1 回の実行結果と、 届かないときの再試行の間隔 (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-03)。
 */

/** done / failed は終わり、 retry は delayMs 後に再実行。 countAttempt: 失敗の回数に数えるか。 */
export type Gen5JobOutcome =
  | { kind: "done"; payload?: string | null }
  | { kind: "failed"; reason: string; payload?: string | null }
  | { kind: "retry"; reason: string; delayMs: number; countAttempt: boolean; payload?: string | null };

const TRANSPORT_RETRY_BASE_MS = 60_000;
const TRANSPORT_RETRY_MAX_MS = 60 * 60_000;

/** 相手に届かないときの次の試行までの間 (1 分から倍々、 上限 1 時間)。 */
export function transportRetryDelay(attempts: number): number {
  return Math.min(TRANSPORT_RETRY_BASE_MS * 2 ** Math.min(Math.max(attempts - 1, 0), 6), TRANSPORT_RETRY_MAX_MS);
}
