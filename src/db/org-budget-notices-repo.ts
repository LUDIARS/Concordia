/**
 * 持ち主へ知らせたしきい値 (org_budget_notices) の読み書き。 段・期間・しきい値ごとに 1 回だけ知らせるための印。
 * 保存期間は 180 日 (spec §10.3)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.4・§10.3
 */
import type Database from "better-sqlite3";

export interface NoticeKey {
  tierKey: string;
  periodKind: "day" | "month";
  periodKey: string;
}

export class OrgBudgetNoticesRepo {
  constructor(private readonly db: Database.Database) {}

  notified(key: NoticeKey): number[] {
    return (this.db.prepare(`SELECT threshold FROM org_budget_notices WHERE tier_key = ? AND period_kind = ? AND period_key = ? ORDER BY threshold`)
      .all(key.tierKey, key.periodKind, key.periodKey) as Array<{ threshold: number }>).map((row) => row.threshold);
  }

  /** 印を付ける。 既に付いていれば false (重ねて知らせない)。 */
  mark(key: NoticeKey, threshold: number, nowMs: number): boolean {
    return this.db.prepare(`
      INSERT INTO org_budget_notices (tier_key, period_kind, period_key, threshold, notified_at) VALUES (?, ?, ?, ?, ?)
      ON CONFLICT DO NOTHING
    `).run(key.tierKey, key.periodKind, key.periodKey, threshold, nowMs).changes > 0;
  }

  purgeOlderThan(cutoffMs: number, limit: number): number {
    return Number(this.db.prepare(`
      DELETE FROM org_budget_notices WHERE rowid IN (SELECT rowid FROM org_budget_notices WHERE notified_at < ? ORDER BY rowid LIMIT ?)
    `).run(Math.floor(cutoffMs), Math.max(1, Math.floor(limit))).changes ?? 0);
  }
}
