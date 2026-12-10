/**
 * 組織キー予算の依頼者の行 (org_budget_people) と、 platform の ID の HMAC へのひも付け (org_budget_person_links) の読み書き。
 * 生の platform ID は受け取らない (HMAC にしてから渡す。 CC-OKB-INV-07)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.2・§10.1
 */
import { dialectOf } from "./port/dialect.js";
import type { RequesterDigest, RequesterPlatform } from "../org-budget/requester-hmac.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface OrgBudgetPersonRow {
  id: string;
  company_id: string;
  display_name: string;
  verified: number;
  created_at: number;
  created_day: string;
  last_used_at: number;
}

export interface OrgBudgetLinkRow {
  id: string;
  person_id: string;
  platform: RequesterPlatform;
  hmac: string;
  key_version: number;
  created_at: number;
  updated_at: number;
}

export class OrgBudgetPeopleRepo {
  constructor(private readonly db: DbQueryable) {}

  async get(personId: string): Promise<OrgBudgetPersonRow | null> {
    return await queryOne<OrgBudgetPersonRow>(this.db, `SELECT * FROM org_budget_people WHERE id = ?`, [personId]);
  }

  /** その会社の行で、 どれかの HMAC にひも付いたもの (版の新しい順に最初のもの)。 */
  async findLink(companyId: string, digests: readonly RequesterDigest[]): Promise<OrgBudgetLinkRow | null> {
    if (digests.length === 0) return null;
    const rows = await this.db.query<OrgBudgetLinkRow>(`
      SELECT l.* FROM org_budget_person_links l JOIN org_budget_people p ON p.id = l.person_id
       WHERE p.company_id = ? AND l.hmac IN (${digests.map(() => "?").join(", ")})
       ORDER BY l.key_version DESC, l.id
    `, [companyId, ...digests.map((digest) => digest.hmac)]);
    return rows[0] ?? null;
  }

  async countCreatedOn(companyId: string, dayKey: string): Promise<number> {
    const row = await queryOne<{ n: number }>(this.db, `SELECT COUNT(*) AS n FROM org_budget_people WHERE company_id = ? AND created_day = ?`, [companyId, dayKey]);
    return Number(row?.n ?? 0);
  }

  async create(input: { personId: string; linkId: string; companyId: string; platform: RequesterPlatform; digest: RequesterDigest; nowMs: number; dayKey: string }): Promise<void> {
    await this.db.exec(`
      INSERT INTO org_budget_people (id, company_id, display_name, verified, created_at, created_day, last_used_at)
      VALUES (?, ?, '', 0, ?, ?, ?)
    `, [input.personId, input.companyId, input.nowMs, input.dayKey, input.nowMs]);
    await this.addLink({ linkId: input.linkId, personId: input.personId, platform: input.platform, digest: input.digest, nowMs: input.nowMs });
  }

  async addLink(input: { linkId: string; personId: string; platform: RequesterPlatform; digest: RequesterDigest; nowMs: number }): Promise<void> {
    await this.db.exec(`
      INSERT INTO org_budget_person_links (id, person_id, platform, hmac, key_version, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?)
    `, [input.linkId, input.personId, input.platform, input.digest.hmac, input.digest.version, input.nowMs, input.nowMs]);
  }

  /** ひも付けを新しい版の HMAC に書き直す (人が来たときにだけ移せる。 §10.2)。 */
  async rekeyLink(linkId: string, digest: RequesterDigest, nowMs: number): Promise<void> {
    await this.db.exec(`UPDATE org_budget_person_links SET hmac = ?, key_version = ?, updated_at = ? WHERE id = ?`,
      [digest.hmac, digest.version, nowMs, linkId]);
  }

  async touch(personId: string, nowMs: number): Promise<void> {
    await this.db.exec(`UPDATE org_budget_people SET last_used_at = ${dialectOf(this.db).greater("last_used_at", "?")} WHERE id = ?`, [nowMs, personId]);
  }

  /** 版ごとのひも付けの数 (鍵を捨ててよいかを見るため)。 */
  async linkCountsByVersion(): Promise<Array<{ key_version: number; n: number }>> {
    return await this.db.query<{ key_version: number; n: number }>(
      `SELECT key_version, COUNT(*) AS n FROM org_budget_person_links GROUP BY key_version ORDER BY key_version`);
  }
}
