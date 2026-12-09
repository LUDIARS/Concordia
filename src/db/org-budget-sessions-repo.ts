/**
 * 組織キーで動いているセッションの数 (起動前の同時セッション数の判定、 spec §6.1 の 5・持ち主の判断 D8)。
 * 数えるのは組織キーのセッション (今は相談 API の `consult-api`) だけ。 個人契約のセッションは数えない。
 * 人と会社は、 相談 API のセッションの metadata の `consult_api.org_budget` (Cc だけが書く印) で見る。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1
 */
import type Database from "better-sqlite3";

const ORG_KEY_PROVIDERS = ["consult-api"] as const;

export class OrgBudgetSessionsRepo {
  constructor(private readonly db: Database.Database) {}

  private count(path: "$.consult_api.org_budget.person_id" | "$.consult_api.org_budget.company_id", value: string): number {
    const placeholders = ORG_KEY_PROVIDERS.map(() => "?").join(", ");
    const row = this.db.prepare(`
      SELECT COUNT(*) AS n FROM sessions
      WHERE status = 'active' AND provider IN (${placeholders}) AND (CASE WHEN json_valid(metadata) THEN json_extract(metadata, ?) END) = ?
    `).get(...ORG_KEY_PROVIDERS, path, value) as { n: number };
    return row.n;
  }

  activeForPerson(personId: string): number {
    return this.count("$.consult_api.org_budget.person_id", personId);
  }

  activeForCompany(companyId: string): number {
    return this.count("$.consult_api.org_budget.company_id", companyId);
  }
}
