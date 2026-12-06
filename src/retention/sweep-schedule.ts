/**
 * 保存期間の掃除をこの周期で走らせるか (純関数、 spec/data/log-retention.md §6.1)。
 *
 * - 夜間窓 (JST 01:00–02:59) の中では、 その夜にまだ成功していなければ走らせる。 窓の長さより前の
 *   成功は「前の夜」なので、 窓の中で 1 回成功したら次の夜まで走らせない (毎周期の空振りを避ける)。
 * - 夜間窓の外でも、 最後の成功から 24 時間を超えていたら走らせる (夜間に Cc が止まっていて掃除が
 *   飛んだ日の取りこぼしを、 次の周期で取り戻す)。 一度も成功していない場合も同じ。
 * - 失敗した直後は `retryAfterMs` の間は再試行しない (失敗し続ける手順で毎周期 DB を叩かない)。
 */

export const RETENTION_WINDOW_MS = 3 * 60 * 60 * 1000;
export const RETENTION_CATCH_UP_AFTER_MS = 24 * 60 * 60 * 1000;
export const RETENTION_RETRY_AFTER_MS = 60 * 60 * 1000;

export interface RetentionScheduleInput {
  readonly nowMs: number;
  readonly inNightWindow: boolean;
  /** 最後に全手順が成功した時刻。 一度も無ければ null。 */
  readonly lastSuccessMs: number | null;
  /** 最後に試した時刻 (成功・失敗を問わない、 プロセス内の記憶)。 無ければ null。 */
  readonly lastAttemptMs: number | null;
}

export function shouldRunRetentionSweep(input: RetentionScheduleInput): boolean {
  if (input.lastAttemptMs !== null && input.nowMs - input.lastAttemptMs < RETENTION_RETRY_AFTER_MS
    && (input.lastSuccessMs === null || input.lastAttemptMs > input.lastSuccessMs)) {
    return false;
  }
  if (input.lastSuccessMs === null) return true;
  const sinceSuccess = input.nowMs - input.lastSuccessMs;
  if (input.inNightWindow) return sinceSuccess >= RETENTION_WINDOW_MS;
  return sinceSuccess > RETENTION_CATCH_UP_AFTER_MS;
}
