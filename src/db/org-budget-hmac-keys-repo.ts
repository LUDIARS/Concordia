/**
 * 依頼者の HMAC の鍵の版の状態 (org_budget_hmac_keys)。 鍵の値は持たない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §10.2
 */
import type Database from "better-sqlite3";
import type { HmacKeyState, KeyVersionState } from "../org-budget/requester-hmac.js";

export class OrgBudgetHmacKeysRepo {
  constructor(private readonly db: Database.Database) {}

  list(): KeyVersionState[] {
    return this.db.prepare(`SELECT version, state FROM org_budget_hmac_keys ORDER BY version`).all() as KeyVersionState[];
  }

  /** 版が無ければ「有効」で足す。 足したら true。 */
  ensure(version: number, nowMs: number): boolean {
    return this.db.prepare(`
      INSERT INTO org_budget_hmac_keys (version, state, created_at, updated_at) VALUES (?, 'active', ?, ?)
      ON CONFLICT(version) DO NOTHING
    `).run(version, nowMs, nowMs).changes > 0;
  }

  setState(version: number, state: HmacKeyState, nowMs: number): boolean {
    return this.db.prepare(`UPDATE org_budget_hmac_keys SET state = ?, updated_at = ? WHERE version = ?`).run(state, nowMs, version).changes > 0;
  }
}
