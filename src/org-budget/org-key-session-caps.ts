/**
 * 会社ごとの同時セッション上限の一覧 (純関数)。 数えるのは組織キーで動いているセッションだけ (持ち主の判断 D8)。
 *
 * 上限は組織キー予算の会社の段の設定 (`max_sessions`。 null は上限なし、 0 は受けない) と、 人ごとの上限
 * (`max_sessions_per_person`、 未設定は既定) から取る。 達しているかは起動前の判定 (`company_concurrency`) と
 * 同じ concurrencyReached で決める。 費用の画面 (同時セッション) と管理の画面が同じ形を使う。
 *
 * 旧の上限 (本社の runtime 設定・子会社の設定の `max_sessions`、 個人契約と組織キーを混ぜて数える) は外した。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1 の 5・§7.1・§12 (D8)
 */
import { maxSessionsPerPerson, type CompanyTierConfig } from "./budget-limits.js";
import { isHeadOffice } from "./budget-tier.js";
import { concurrencyReached } from "./budget-admission.js";

export interface OrgKeySessionCapRow {
  /** 予算の会社 ID (本社は `hq`)。 */
  company_id: string;
  name: string;
  head_office: boolean;
  /** 組織キーで動いているセッションの数。 */
  active: number;
  /** 会社の同時セッション上限。 null は上限なし。 */
  max: number | null;
  /** 人ごとの同時セッション上限 (未設定は既定)。 */
  max_per_person: number;
  /** 上限に達しているか (新しい組織キーのセッションを始めない)。 */
  reached: boolean;
}

export function buildOrgKeySessionCapRows(input: {
  companies: ReadonlyArray<{ companyId: string; name: string; config: CompanyTierConfig | null }>;
  /** 会社 ID ごとの、 組織キーで動いているセッションの数。 */
  active: ReadonlyMap<string, number>;
}): OrgKeySessionCapRow[] {
  const rows = input.companies.map((company): OrgKeySessionCapRow => {
    const active = Math.max(0, Math.floor(input.active.get(company.companyId) ?? 0));
    const max = company.config?.maxSessions ?? null;
    return {
      company_id: company.companyId,
      name: company.name,
      head_office: isHeadOffice(company.companyId),
      active,
      max,
      max_per_person: maxSessionsPerPerson(company.config),
      reached: concurrencyReached({ active, cap: max }),
    };
  });
  // 本社を先頭に、 あとは渡された順。
  return [...rows.filter((row) => row.head_office), ...rows.filter((row) => !row.head_office)];
}
