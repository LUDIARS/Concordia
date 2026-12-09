/**
 * 組織キー予算の表の、 保存期間を過ぎた行を消す SQL (spec/feature/org-key-budget.md SPEC-CC-ORG-KEY-BUDGET §10.3)。
 *
 * どの手順も cutoff (ms) より古い対象を最大 `limit` 件消し、 消した件数を返す (retention-sweep がチャンクに割って繰り返す)。
 * 日・月の集計は期間の鍵 (日本時間の `YYYY-MM-DD` / `YYYY-MM`) で比べ、 cutoff を含む日・月は残す。
 *
 * 管理の記録 (`org_budget_admin_log`) と知らせの記録 (`org_budget_notices`) は B6 の repo が持つ (ここでは扱わない)。
 * 予約は期限 (数十分) で台帳へ移す (store の expireReservations)。
 *
 * SRP: 期限切れの SQL だけ。 期間の値と繰り返しは retention-runtime / retention-sweep。
 */
import type Database from "better-sqlite3";
import { budgetPeriodKeys } from "../org-budget/budget-period.js";

const cap = (limit: number): number => Math.max(1, Math.floor(limit));

export class OrgBudgetRetentionRepo {
  constructor(private readonly db: Database.Database) {}

  /** 台帳の行 (1 呼び出し 1 行)。 */
  purgeLedgerOlderThan(cutoffMs: number, limit: number): number {
    return this.run(`DELETE FROM org_budget_ledger WHERE id IN (SELECT id FROM org_budget_ledger WHERE at < ? ORDER BY at LIMIT ?)`,
      Math.floor(cutoffMs), cap(limit));
  }

  /** 止めた記録 (最後に止めた時刻から)。 */
  purgeRefusalsOlderThan(cutoffMs: number, limit: number): number {
    return this.run(`DELETE FROM org_budget_refusals WHERE id IN (SELECT id FROM org_budget_refusals WHERE last_at < ? ORDER BY id LIMIT ?)`,
      Math.floor(cutoffMs), cap(limit));
  }

  /** 日の集計 (全部の段)。 */
  purgeDayUsageBefore(cutoffMs: number, limit: number): number {
    return this.run(`
      DELETE FROM org_budget_usage WHERE rowid IN (
        SELECT rowid FROM org_budget_usage WHERE period_kind = 'day' AND period_key < ? LIMIT ?)
    `, budgetPeriodKeys(cutoffMs).day, cap(limit));
  }

  /** 人の段の月の集計。 */
  purgePersonMonthUsageBefore(cutoffMs: number, limit: number): number {
    return this.run(`
      DELETE FROM org_budget_usage WHERE rowid IN (
        SELECT rowid FROM org_budget_usage WHERE period_kind = 'month' AND tier_key LIKE 'person:%' AND period_key < ? LIMIT ?)
    `, budgetPeriodKeys(cutoffMs).month, cap(limit));
  }

  /** 会社・組織 (と Cc 自身) の段の月の集計。 */
  purgeTierMonthUsageBefore(cutoffMs: number, limit: number): number {
    return this.run(`
      DELETE FROM org_budget_usage WHERE rowid IN (
        SELECT rowid FROM org_budget_usage WHERE period_kind = 'month' AND tier_key NOT LIKE 'person:%' AND period_key < ? LIMIT ?)
    `, budgetPeriodKeys(cutoffMs).month, cap(limit));
  }

  /** 人のセッションの集計 (最後に動いた時刻から)。 */
  purgeSessionUsageOlderThan(cutoffMs: number, limit: number): number {
    return this.run(`
      DELETE FROM org_budget_usage WHERE rowid IN (
        SELECT rowid FROM org_budget_usage WHERE period_kind = 'session' AND updated_at < ? LIMIT ?)
    `, Math.floor(cutoffMs), cap(limit));
  }

  /**
   * 最後の使用から期限を過ぎた依頼者の行。 ひも付け・人の上書き・人の段の集計と一緒に消す。 消した依頼者の数を返す。
   * 台帳・予約に残る `person:<id>` は内部の行 ID で、 行が消えると誰も指さない (台帳は自分の期限で消える)。
   */
  purgeInactivePeople(cutoffMs: number, limit: number): number {
    const ids = (this.db.prepare(`SELECT id FROM org_budget_people WHERE last_used_at < ? ORDER BY last_used_at LIMIT ?`)
      .all(Math.floor(cutoffMs), cap(limit)) as Array<{ id: string }>).map((row) => row.id);
    if (ids.length === 0) return 0;
    const ids_ = JSON.stringify(ids);
    const tiers = JSON.stringify(ids.map((id) => `person:${id}`));
    this.db.transaction(() => {
      this.run(`DELETE FROM org_budget_person_links WHERE person_id IN (SELECT value FROM json_each(?))`, ids_);
      this.run(`DELETE FROM org_budget_limits WHERE tier_key IN (SELECT value FROM json_each(?))`, tiers);
      this.run(`DELETE FROM org_budget_usage WHERE tier_key IN (SELECT value FROM json_each(?))`, tiers);
      this.run(`DELETE FROM org_budget_people WHERE id IN (SELECT value FROM json_each(?))`, ids_);
    })();
    return ids.length;
  }

  private run(sql: string, ...args: unknown[]): number {
    return Number(this.db.prepare(sql).run(...args).changes ?? 0);
  }
}
