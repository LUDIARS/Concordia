/**
 * 組織キー予算の管理の記録 (org_budget_admin_log) の読み書き。
 *
 * - 書くのは時刻・種類・対象・前後の値・持ち主の書いた理由だけ。 生の platform ID と相談の本文は書かない (CC-OKB-INV-07)。
 *   対象の人は内部の行 ID (`person:<id>`) で書く。
 * - 保存期間 (spec §10.3): 行は 1 年で消す。 対象の人の印は 180 日で `redacted` にする。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1・§10.3
 */
import type Database from "better-sqlite3";

export interface OrgBudgetAdminLogRow {
  id: number;
  at: number;
  action: string;
  target: string;
  before_json: string | null;
  after_json: string | null;
  reason: string;
}

export interface OrgBudgetAdminLogEntry {
  at: number;
  action: string;
  target: string;
  before: unknown;
  after: unknown;
  reason: string;
}

/** 対象の人の印を消したあとの値。 */
export const REDACTED_TARGET = "redacted";

const json = (value: unknown): string | null => (value === undefined || value === null ? null : JSON.stringify(value));

export class OrgBudgetAdminLogRepo {
  constructor(private readonly db: Database.Database) {}

  append(entry: OrgBudgetAdminLogEntry): void {
    this.db.prepare(`INSERT INTO org_budget_admin_log (at, action, target, before_json, after_json, reason) VALUES (?, ?, ?, ?, ?, ?)`)
      .run(entry.at, entry.action, entry.target, json(entry.before), json(entry.after), entry.reason);
  }

  /** 新しい順。 */
  list(input: { limit: number; offset: number }): { rows: OrgBudgetAdminLogRow[]; total: number } {
    const rows = this.db.prepare(`SELECT * FROM org_budget_admin_log ORDER BY at DESC, id DESC LIMIT ? OFFSET ?`)
      .all(input.limit, input.offset) as OrgBudgetAdminLogRow[];
    const total = (this.db.prepare(`SELECT COUNT(*) AS n FROM org_budget_admin_log`).get() as { n: number }).n;
    return { rows, total };
  }

  /** cutoffMs より前の行を消す (1 年)。 */
  purgeOlderThan(cutoffMs: number, limit: number): number {
    return Number(this.db.prepare(`
      DELETE FROM org_budget_admin_log WHERE id IN (SELECT id FROM org_budget_admin_log WHERE at < ? ORDER BY id LIMIT ?)
    `).run(Math.floor(cutoffMs), Math.max(1, Math.floor(limit))).changes ?? 0);
  }

  /** cutoffMs より前の、 人を対象にした行の対象の印を `redacted` にする (180 日)。 */
  redactPersonTargetsOlderThan(cutoffMs: number, limit: number): number {
    return Number(this.db.prepare(`
      UPDATE org_budget_admin_log SET target = ?
       WHERE id IN (SELECT id FROM org_budget_admin_log WHERE at < ? AND target LIKE 'person:%' ORDER BY id LIMIT ?)
    `).run(REDACTED_TARGET, Math.floor(cutoffMs), Math.max(1, Math.floor(limit))).changes ?? 0);
  }
}
