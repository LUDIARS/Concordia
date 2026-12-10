/**
 * 組織キー予算の管理の API (B6) が使う行の出し入れ: 依頼者の一覧、 ひも付けの付け外し、 行をまとめる・分ける、
 * 台帳と止めた記録の一覧。 判定はせず、 トランザクションも張らない (呼び出し側の管理のサービスが張る)。
 *
 * 生の platform ID は受け取らない・返さない (HMAC にしてから渡す。 CC-OKB-INV-07)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.2・§7.1
 */
import { dialectOf } from "./port/dialect.js";
import type { OrgBudgetLedgerRow } from "./org-budget-ledger-repo.js";
import type { OrgBudgetLinkRow, OrgBudgetPersonRow } from "./org-budget-people-repo.js";
import type { OrgBudgetRefusalRow } from "./org-budget-refusals-repo.js";
import { queryOne } from "./port/db-port.js";
import type { DbParams, DbQueryable } from "./port/types.js";

export interface OrgBudgetPersonListRow extends OrgBudgetPersonRow {
  link_count: number;
}

export interface Page {
  limit: number;
  offset: number;
}

async function countOf(db: DbQueryable, sql: string, params: DbParams): Promise<number> {
  return Number((await queryOne<{ n: number }>(db, sql, params))?.n ?? 0);
}

export class OrgBudgetAdminRepo {
  constructor(private readonly db: DbQueryable) {}

  async listPeople(input: Page & { companyId: string | null }): Promise<{ rows: OrgBudgetPersonListRow[]; total: number }> {
    const where = input.companyId === null ? "" : "WHERE p.company_id = ?";
    const filter: DbParams = input.companyId === null ? [] : [input.companyId];
    const rows = await this.db.query<OrgBudgetPersonListRow>(`
      SELECT p.*, (SELECT COUNT(*) FROM org_budget_person_links l WHERE l.person_id = p.id) AS link_count
        FROM org_budget_people p ${where}
       ORDER BY p.company_id, p.created_at, p.id LIMIT ? OFFSET ?
    `, [...filter, input.limit, input.offset]);
    const total = await countOf(this.db, `SELECT COUNT(*) AS n FROM org_budget_people p ${where}`, filter);
    return { rows, total };
  }

  /** どれかの HMAC にひも付いた行 (会社をまたいで。 本人から聞かれた持ち主が行を探すとき)。 */
  async findPeopleByHmacs(hmacs: readonly string[]): Promise<OrgBudgetPersonListRow[]> {
    if (hmacs.length === 0) return [];
    return await this.db.query<OrgBudgetPersonListRow>(`
      SELECT p.*, (SELECT COUNT(*) FROM org_budget_person_links c WHERE c.person_id = p.id) AS link_count
        FROM org_budget_people p
       WHERE p.id IN (SELECT l.person_id FROM org_budget_person_links l WHERE l.hmac IN (${hmacs.map(() => "?").join(", ")}))
       ORDER BY p.company_id, p.created_at, p.id
    `, [...hmacs]);
  }

  async listLinks(personId: string): Promise<OrgBudgetLinkRow[]> {
    return await this.db.query<OrgBudgetLinkRow>(`SELECT * FROM org_budget_person_links WHERE person_id = ? ORDER BY created_at, id`, [personId]);
  }

  async getLink(linkId: string): Promise<OrgBudgetLinkRow | null> {
    return await queryOne<OrgBudgetLinkRow>(this.db, `SELECT * FROM org_budget_person_links WHERE id = ?`, [linkId]);
  }

  /** その会社で、 どれかの HMAC にひも付いた行 (同じ人を 2 つの行に付けないため)。 */
  async findLinkInCompany(companyId: string, hmacs: readonly string[]): Promise<OrgBudgetLinkRow | null> {
    if (hmacs.length === 0) return null;
    return await queryOne<OrgBudgetLinkRow>(this.db, `
      SELECT l.* FROM org_budget_person_links l JOIN org_budget_people p ON p.id = l.person_id
       WHERE p.company_id = ? AND l.hmac IN (${hmacs.map(() => "?").join(", ")}) LIMIT 1
    `, [companyId, ...hmacs]);
  }

  async deleteLink(linkId: string): Promise<boolean> {
    return (await this.db.exec(`DELETE FROM org_budget_person_links WHERE id = ?`, [linkId])).changes > 0;
  }

  async moveLinks(fromPersonId: string, intoPersonId: string, nowMs: number): Promise<number> {
    return (await this.db.exec(`UPDATE org_budget_person_links SET person_id = ?, updated_at = ? WHERE person_id = ?`,
      [intoPersonId, nowMs, fromPersonId])).changes;
  }

  async moveLink(linkId: string, intoPersonId: string, nowMs: number): Promise<void> {
    await this.db.exec(`UPDATE org_budget_person_links SET person_id = ?, updated_at = ? WHERE id = ?`, [intoPersonId, nowMs, linkId]);
  }

  /** ひも付けを持たない依頼者の行を作る (行を分けるとき)。 */
  async createPerson(input: { personId: string; companyId: string; displayName: string; verified: boolean; nowMs: number; dayKey: string }): Promise<void> {
    await this.db.exec(`
      INSERT INTO org_budget_people (id, company_id, display_name, verified, created_at, created_day, last_used_at) VALUES (?, ?, ?, ?, ?, ?, ?)
    `, [input.personId, input.companyId, input.displayName, input.verified ? 1 : 0, input.nowMs, input.dayKey, input.nowMs]);
  }

  async setDisplayName(personId: string, displayName: string): Promise<void> {
    await this.db.exec(`UPDATE org_budget_people SET display_name = ? WHERE id = ?`, [displayName, personId]);
  }

  async setVerified(personId: string, verified: boolean): Promise<void> {
    await this.db.exec(`UPDATE org_budget_people SET verified = ? WHERE id = ?`, [verified ? 1 : 0, personId]);
  }

  async mergeLastUsed(fromPersonId: string, intoPersonId: string): Promise<void> {
    await this.db.exec(`
      UPDATE org_budget_people SET last_used_at = ${dialectOf(this.db).greater("last_used_at", "(SELECT p.last_used_at FROM org_budget_people p WHERE p.id = ?)")} WHERE id = ?
    `, [fromPersonId, intoPersonId]);
  }

  async deletePerson(personId: string): Promise<void> {
    await this.db.exec(`DELETE FROM org_budget_people WHERE id = ?`, [personId]);
  }

  async deleteLimits(tierKey: string): Promise<void> {
    await this.db.exec(`DELETE FROM org_budget_limits WHERE tier_key = ?`, [tierKey]);
  }

  /** 台帳と予約の行の枠を付け替える (行をまとめたとき、 夜の照合が新しい行で数えるように)。 */
  async retagSubjectTier(fromTier: string, intoTier: string): Promise<void> {
    await this.db.exec(`UPDATE org_budget_ledger SET subject_tier = ? WHERE subject_tier = ?`, [intoTier, fromTier]);
    await this.db.exec(`UPDATE org_budget_reservations SET subject_tier = ? WHERE subject_tier = ?`, [intoTier, fromTier]);
  }

  /** 集計の升目を fromTier から intoTier へ足し込み、 fromTier の升目を消す。 */
  async mergeUsage(fromTier: string, intoTier: string, nowMs: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns, updated_at)
      SELECT ?, period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns, ? FROM org_budget_usage WHERE tier_key = ?
      ON CONFLICT(tier_key, period_kind, period_key) DO UPDATE SET
        settled_micro_usd = org_budget_usage.settled_micro_usd + excluded.settled_micro_usd,
        settled_turns = org_budget_usage.settled_turns + excluded.settled_turns,
        reserved_micro_usd = org_budget_usage.reserved_micro_usd + excluded.reserved_micro_usd,
        reserved_turns = org_budget_usage.reserved_turns + excluded.reserved_turns,
        updated_at = excluded.updated_at
    `, [intoTier, nowMs, fromTier]);
    await this.db.exec(`DELETE FROM org_budget_usage WHERE tier_key = ?`, [fromTier]);
  }

  /** 台帳 (新しい順)。 本文の列は表に無い。 */
  async listLedger(input: Page & { sinceMs: number | null; companyTier: string | null }): Promise<{ rows: OrgBudgetLedgerRow[]; total: number }> {
    const conditions: string[] = [];
    const filter: Array<string | number> = [];
    if (input.sinceMs !== null) { conditions.push("at >= ?"); filter.push(input.sinceMs); }
    if (input.companyTier !== null) { conditions.push("company_tier = ?"); filter.push(input.companyTier); }
    const where = conditions.length ? `WHERE ${conditions.join(" AND ")}` : "";
    const rows = await this.db.query<OrgBudgetLedgerRow>(`SELECT * FROM org_budget_ledger ${where} ORDER BY at DESC, id DESC LIMIT ? OFFSET ?`,
      [...filter, input.limit, input.offset]);
    const total = await countOf(this.db, `SELECT COUNT(*) AS n FROM org_budget_ledger ${where}`, filter);
    return { rows, total };
  }

  /** 止めた記録 (新しい順)。 */
  async listRefusals(input: Page & { sinceMs: number | null }): Promise<{ rows: OrgBudgetRefusalRow[]; total: number }> {
    const where = input.sinceMs === null ? "" : "WHERE last_at >= ?";
    const filter: DbParams = input.sinceMs === null ? [] : [input.sinceMs];
    const rows = await this.db.query<OrgBudgetRefusalRow>(`SELECT * FROM org_budget_refusals ${where} ORDER BY last_at DESC, id DESC LIMIT ? OFFSET ?`,
      [...filter, input.limit, input.offset]);
    const total = await countOf(this.db, `SELECT COUNT(*) AS n FROM org_budget_refusals ${where}`, filter);
    return { rows, total };
  }
}
