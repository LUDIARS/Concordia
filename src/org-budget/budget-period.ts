/**
 * 組織キー予算の期間の区切り (純関数)。 日と月は日本時間 (Asia/Tokyo) の 0 時と月初で区切る (持ち主の判断 D1)。
 * Asia/Tokyo は夏時間を持たない (1951 年以降) ので、 UTC+9 の固定のずれで計算する。 Intl に頼らず決定的にする。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.4・§6.4
 */

const HOUR_MS = 3_600_000;
const DAY_MS = 24 * HOUR_MS;
const JST_OFFSET_MS = 9 * HOUR_MS;

export type BudgetPeriodKind = "day" | "month" | "session";

/** 日の鍵 `YYYY-MM-DD` と月の鍵 `YYYY-MM` (日本時間)。 */
export interface BudgetPeriodKeys {
  day: string;
  month: string;
}

export interface TimeRange {
  /** 含む。 */
  startMs: number;
  /** 含まない。 */
  endMs: number;
}

function jstParts(nowMs: number): { year: number; month: number; day: number } {
  if (!Number.isFinite(nowMs)) throw new RangeError(`nowMs must be finite: ${nowMs}`);
  const shifted = new Date(nowMs + JST_OFFSET_MS);
  return { year: shifted.getUTCFullYear(), month: shifted.getUTCMonth() + 1, day: shifted.getUTCDate() };
}

const pad = (n: number, width = 2): string => String(n).padStart(width, "0");

export function budgetPeriodKeys(nowMs: number): BudgetPeriodKeys {
  const { year, month, day } = jstParts(nowMs);
  return { day: `${pad(year, 4)}-${pad(month)}-${pad(day)}`, month: `${pad(year, 4)}-${pad(month)}` };
}

/** 日本時間のその日 (0 時から翌日 0 時の前まで)。 */
export function budgetDayRange(nowMs: number): TimeRange {
  const startMs = Math.floor((nowMs + JST_OFFSET_MS) / DAY_MS) * DAY_MS - JST_OFFSET_MS;
  return { startMs, endMs: startMs + DAY_MS };
}

/** 日本時間のその月 (1 日 0 時から翌月 1 日 0 時の前まで)。 */
export function budgetMonthRange(nowMs: number): TimeRange {
  const { year, month } = jstParts(nowMs);
  return {
    startMs: Date.UTC(year, month - 1, 1) - JST_OFFSET_MS,
    endMs: Date.UTC(year, month, 1) - JST_OFFSET_MS,
  };
}

/** 止めた記録をまとめる 1 時間の枠の始まり (§6.4: 同じ依頼者・同じ理由は 1 時間に 1 行)。 */
export function refusalBucketStartMs(nowMs: number): number {
  return Math.floor(nowMs / HOUR_MS) * HOUR_MS;
}
