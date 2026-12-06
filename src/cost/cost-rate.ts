/**
 * Codex の rate-limit (used%) とリセット時刻。 Claude の利用枠は claude-usage.ts の型で持つ (現状は取得しない)。
 * cost-report (描画) と codex-rate-limits (取得) の両方から参照されるため、
 * 循環 import を避けて独立モジュールに置く。
 */
export interface CostRate {
  /** Provider explicitly omitted these windows; missing metadata means unknown. */
  absentWindows?: readonly ("fiveHour" | "weekly")[];
  used5h: number | null;
  usedWeekly: number | null;
  reset5hAt: number | null;
  resetWeeklyAt: number | null;
  plan: string | null;
}
