/**
 * 組織キー予算の管理の API (B6) が使う行の出し入れ: 依頼者の一覧、 ひも付けの付け外し、 行をまとめる・分ける、
 * 台帳と止めた記録の一覧。 判定はせず、 トランザクションも張らない (呼び出し側の管理のサービスが張る)。
 *
 * 生の platform ID は受け取らない・返さない (HMAC にしてから渡す。 CC-OKB-INV-07)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.2・§7.1
 */
import type Database from "better-sqlite3";
import type { OrgBudgetLedgerRow } from "./org-budget-ledger-repo.js";
import type { OrgBudgetLinkRow, OrgBudgetPersonRow } from "./org-budget-people-repo.js";
import type { OrgBudgetRefusalRow } from "./org-budget-refusals-repo.js";

export interface OrgBudgetPersonListRow extends OrgBudgetPersonRow {
  link_count: number;
}

export interface Page {
  limit: number;
  offset: number;
}

export class OrgBudgetAdminRepo {
  constructor(private readonly db: Database.Database) {}

  listPeople(input: Page & { companyId: string | null }): { rows: OrgBudgetPersonListRow[]; total: number } {
    const where = input.companyId === null ? "" : "WHERE p.company_id = @company";
    const params = { company: input.companyId, limit: input.limit, offset: input.offset };
    const rows = this.db.prepare(`
      SELECT p.*, (SELECT COUNT(*) FROM org_budget_person_links l WHERE l.person_id = p.id) AS link_count
        FROM org_budget_people p ${where}
       ORDER BY p.company_id, p.created_at, p.id LIMIT @limit OFFSET @offset
    `).all(params) as OrgBudgetPersonListRow[];
    const total = (this.db.prepare(`SELECT COUNT(*) AS n FROM org_budget_people p ${where}`).get(params) as { n: number }).n;
    return { rows, total };
  }

  /** どれかの HMAC にひも付いた行 (会社をまたいで。 本人から聞かれた持ち主が行を探すとき)。 */
  findPeopleByHmacs(hmacs: readonly string[]): OrgBudgetPersonListRow[] {
    if (hmacs.length === 0) return [];
    return this.db.prepare(`
      SELECT p.*, (SELECT COUNT(*) FROM org_budget_person_links c WHERE c.person_id = p.id) AS link_count
        FROM org_budget_people p
       WHERE p.id IN (SELECT l.person_id FROM org_budget_person_links l WHERE l.hmac IN (${hmacs.map(() => "?").join(", ")}))
       ORDER BY p.company_id, p.created_at, p.id
    `).all(...hmacs) as OrgBudgetPersonListRow[];
  }

  listLinks(personId: string): OrgBudgetLinkRow[] {
    return this.db.prepare(`SELECT * FROM org_budget_person_links WHERE person_id = ? ORDER BY created_at, id`).all(personId) as OrgBudgetLinkRow[];
  }

  getLink(linkId: string): OrgBudgetLinkRow | null {
    return (this.db.prepare(`SELECT * FROM org_budget_person_links WHERE id = ?`).get(linkId) as OrgBudgetLinkRow | undefined) ?? null;
  }

  /** その会社で、 どれかの HMAC にひも付いた行 (同じ人を 2 つの行に付けないため)。 */
  findLinkInCompany(companyId: string, hmacs: readonly string[]): OrgBudgetLinkRow | null {
    if (hmacs.length === 0) return null;
    return (this.db.prepare(`
      SELECT l.* FROM org_budget_person_links l JOIN org_budget_people p ON p.id = l.person_id
       WHERE p.company_id = ? AND l.hmac IN (${hmacs.map(() => "?").join(", ")}) LIMIT 1
    `).get(companyId, ...hmacs) as OrgBudgetLinkRow | undefined) ?? null;
  }

  deleteLink(linkId: string): boolean {
    return this.db.prepare(`DELETE FROM org_budget_person_links WHERE id = ?`).run(linkId).changes > 0;
  }

  moveLinks(fromPersonId: string, intoPersonId: string, nowMs: number): number {
    return this.db.prepare(`UPDATE org_budget_person_links SET person_id = ?, updated_at = ? WHERE person_id = ?`)
      .run(intoPersonId, nowMs, fromPersonId).changes;
  }

  moveLink(linkId: string, intoPersonId: string, nowMs: number): void {
    this.db.prepare(`UPDATE org_budget_person_links SET person_id = ?, updated_at = ? WHERE id = ?`).run(intoPersonId, nowMs, linkId);
  }

  /** ひも付けを持たない依頼者の行を作る (行を分けるとき)。 */
  createPerson(input: { personId: string; companyId: string; displayName: string; verified: boolean; nowMs: number; dayKey: string }): void {
    this.db.prepare(`
      INSERT INTO org_budget_people (id, company_id, display_name, verified, created_at, created_day, last_used_at) VALUES (?, ?, ?, ?, ?, ?, ?)
    `).run(input.personId, input.companyId, input.displayName, input.verified ? 1 : 0, input.nowMs, input.dayKey, input.nowMs);
  }

  setDisplayName(personId: string, displayName: string): void {
    this.db.prepare(`UPDATE org_budget_people SET display_name = ? WHERE id = ?`).run(displayName, personId);
  }

  setVerified(personId: string, verified: boolean): void {
    this.db.prepare(`UPDATE org_budget_people SET verified = ? WHERE id = ?`).run(verified ? 1 : 0, personId);
  }

  mergeLastUsed(fromPersonId: string, intoPersonId: string): void {
    this.db.prepare(`
      UPDATE org_budget_people SET last_used_at = MAX(last_used_at, (SELECT last_used_at FROM org_budget_people WHERE id = ?)) WHERE id = ?
    `).run(fromPersonId, intoPersonId);
  }

  deletePerson(personId: string): void {
    this.db.prepare(`DELETE FROM org_budget_people WHERE id = ?`).run(personId);
  }

  deleteLimits(tierKey: string): void {
    this.db.prepare(`DELETE FROM org_budget_limits WHERE tier_key = ?`).run(tierKey);
  }

  /** 台帳と予約の行の枠を付け替える (行をまとめたとき、 夜の照合が新しい行で数えるように)。 */
  retagSubjectTier(fromTier: string, intoTier: string): void {
    this.db.prepare(`UPDATE org_budget_ledger SET subject_tier = ? WHERE subject_tier = ?`).run(intoTier, fromTier);
    this.db.prepare(`UPDATE org_budget_reservations SET subject_tier = ? WHERE subject_tier = ?`).run(intoTier, fromTier);
  }

  /** 集計の升目を fromTier から intoTier へ足し込み、 fromTier の升目を消す。 */
  mergeUsage(fromTier: string, intoTier: string, nowMs: number): void {
    this.db.prepare(`
      INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns, updated_at)
      SELECT ?, period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns, ? FROM org_budget_usage WHERE tier_key = ?
      ON CONFLICT(tier_key, period_kind, period_key) DO UPDATE SET
        settled_micro_usd = settled_micro_usd + excluded.settled_micro_usd,
        settled_turns = settled_turns + excluded.settled_turns,
        reserved_micro_usd = reserved_micro_usd + excluded.reserved_micro_usd,
        reserved_turns = reserved_turns + excluded.reserved_turns,
        updated_at = excluded.updated_at
    `).run(intoTier, nowMs, fromTier);
    this.db.prepare(`DELETE FROM org_budget_usage WHERE tier_key = ?`).run(fromTier);
  }

  /** 台帳 (新しい順)。 本文の列は表に無い。 */
  listLedger(input: Page & { sinceMs: number | null; companyTier: string | null }): { rows: OrgBudgetLedgerRow[]; total: number } {
    const conditions = [
      ...(input.sinceMs === null ? [] : ["at >= @since"]),
      ...(input.companyTier === null ? [] : ["company_tier = @company"]),
    ];
    const where = conditions.length ? `WHERE ${conditions.join(" AND ")}` : "";
    const params = { since: input.sinceMs, company: input.companyTier, limit: input.limit, offset: input.offset };
    const rows = this.db.prepare(`SELECT * FROM org_budget_ledger ${where} ORDER BY at DESC, id DESC LIMIT @limit OFFSET @offset`).all(params) as OrgBudgetLedgerRow[];
    const total = (this.db.prepare(`SELECT COUNT(*) AS n FROM org_budget_ledger ${where}`).get(params) as { n: number }).n;
    return { rows, total };
  }

  /** 止めた記録 (新しい順)。 */
  listRefusals(input: Page & { sinceMs: number | null }): { rows: OrgBudgetRefusalRow[]; total: number } {
    const where = input.sinceMs === null ? "" : "WHERE last_at >= @since";
    const params = { since: input.sinceMs, limit: input.limit, offset: input.offset };
    const rows = this.db.prepare(`SELECT * FROM org_budget_refusals ${where} ORDER BY last_at DESC, id DESC LIMIT @limit OFFSET @offset`).all(params) as OrgBudgetRefusalRow[];
    const total = (this.db.prepare(`SELECT COUNT(*) AS n FROM org_budget_refusals ${where}`).get(params) as { n: number }).n;
    return { rows, total };
  }
}
