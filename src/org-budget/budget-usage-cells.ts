/**
 * 1 つの予約・台帳の行が数えられる集計の升目 (純関数)。 予約・精算・期限切れ・夜の照合で同じ升目を使う。
 *
 * - 組織・会社・枠のそれぞれの日と月。 人の枠はそのセッションも数える (Cc 自身のワンショットはセッションを持たない)。
 * - 段の鍵の並び (lockOrder) は、 Postgres で段の行を `SELECT … FOR UPDATE` するときの決まった順番 (§6.3、 B12)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.3
 */
import type { BudgetPeriodKind } from "./budget-period.js";

export interface UsageCell {
  tierKey: string;
  periodKind: BudgetPeriodKind;
  periodKey: string;
}

/** 升目を決めるのに要る、 予約・台帳の行の項目。 */
export interface CellSource {
  orgTier: string;
  companyTier: string;
  subjectTier: string;
  dayKey: string;
  monthKey: string;
  sessionId: string | null;
}

/**
 * 人ごとの削除で人の段を外した予約・台帳の行の枠 (§10.4 の「人の段を外す」)。 この枠の升目は数えない
 * (会社・組織の額は残し、 消した人の升目を作り直さない)。
 */
export const REDACTED_SUBJECT_TIER = "redacted";

export function usageCells(source: CellSource): UsageCell[] {
  const cells: UsageCell[] = [];
  const tiers = source.subjectTier === REDACTED_SUBJECT_TIER ? [source.orgTier, source.companyTier] : [source.orgTier, source.companyTier, source.subjectTier];
  for (const tierKey of tiers) {
    cells.push({ tierKey, periodKind: "day", periodKey: source.dayKey }, { tierKey, periodKind: "month", periodKey: source.monthKey });
  }
  if (source.subjectTier.startsWith("person:") && source.sessionId) {
    cells.push({ tierKey: source.subjectTier, periodKind: "session", periodKey: source.sessionId });
  }
  return cells;
}

export function usageCellId(cell: UsageCell): string {
  return `${cell.tierKey}\n${cell.periodKind}\n${cell.periodKey}`;
}

/** 行ロックの決まった順番 (段の鍵の辞書順、 重なりを除く)。 */
export function lockOrder(tierKeys: readonly string[]): string[] {
  return [...new Set(tierKeys)].sort();
}
