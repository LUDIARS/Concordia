/**
 * 組織キーで動いているセッションの数 (起動前の同時セッション数の判定、 spec §6.1 の 5・持ち主の判断 D8)。
 * 数えるのは組織キーのセッション (今は相談 API の `consult-api`) だけ。 個人契約のセッションは数えない。
 * 人と会社は、 相談 API のセッションの metadata の `consult_api.org_budget` (Cc だけが書く印) で見る。
 *
 * 会社ごとの一覧 (activeByCompany) は予算の画面の同時セッションの表示が使う。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1・§7.4
 */
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

const ORG_KEY_PROVIDERS = ["consult-api"] as const;

export class OrgBudgetSessionsRepo {
  constructor(private readonly db: DbQueryable) {}

  private async count(path: "$.consult_api.org_budget.person_id" | "$.consult_api.org_budget.company_id", value: string): Promise<number> {
    const placeholders = ORG_KEY_PROVIDERS.map(() => "?").join(", ");
    const row = await queryOne<{ n: number }>(this.db, `
      SELECT COUNT(*) AS n FROM sessions
      WHERE status = 'active' AND provider IN (${placeholders}) AND (CASE WHEN json_valid(metadata) THEN json_extract(metadata, ?) END) = ?
    `, [...ORG_KEY_PROVIDERS, path, value]);
    return Number(row?.n ?? 0);
  }

  activeForPerson(personId: string): Promise<number> {
    return this.count("$.consult_api.org_budget.person_id", personId);
  }

  activeForCompany(companyId: string): Promise<number> {
    return this.count("$.consult_api.org_budget.company_id", companyId);
  }

  /** 会社 ID ごとの数 (予算の画面の同時セッション)。 起動前の判定と同じ印 (`company_id`) で数え、 印の無いものは数えない。 */
  async activeByCompany(): Promise<Map<string, number>> {
    const placeholders = ORG_KEY_PROVIDERS.map(() => "?").join(", ");
    const rows = await this.db.query<{ company_id: string; n: number }>(`
      SELECT company_id, COUNT(*) AS n FROM (
        SELECT CASE WHEN json_valid(metadata) THEN json_extract(metadata, '$.consult_api.org_budget.company_id') END AS company_id
        FROM sessions WHERE status = 'active' AND provider IN (${placeholders})
      ) WHERE company_id IS NOT NULL GROUP BY company_id
    `, [...ORG_KEY_PROVIDERS]);
    return new Map(rows.map((row) => [row.company_id, Number(row.n)]));
  }
}
