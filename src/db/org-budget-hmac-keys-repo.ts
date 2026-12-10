/**
 * 依頼者の HMAC の鍵の版の状態 (org_budget_hmac_keys)。 鍵の値は持たない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §10.2
 */
import type { DbQueryable } from "./port/types.js";
import type { HmacKeyState, KeyVersionState } from "../org-budget/requester-hmac.js";

export class OrgBudgetHmacKeysRepo {
  constructor(private readonly db: DbQueryable) {}

  async list(): Promise<KeyVersionState[]> {
    return await this.db.query<KeyVersionState>(`SELECT version, state FROM org_budget_hmac_keys ORDER BY version`);
  }

  /** 版が無ければ「有効」で足す。 足したら true。 */
  async ensure(version: number, nowMs: number): Promise<boolean> {
    return (await this.db.exec(`
      INSERT INTO org_budget_hmac_keys (version, state, created_at, updated_at) VALUES (?, 'active', ?, ?)
      ON CONFLICT(version) DO NOTHING
    `, [version, nowMs, nowMs])).changes > 0;
  }

  async setState(version: number, state: HmacKeyState, nowMs: number): Promise<boolean> {
    return (await this.db.exec(`UPDATE org_budget_hmac_keys SET state = ?, updated_at = ? WHERE version = ?`, [state, nowMs, version])).changes > 0;
  }
}
