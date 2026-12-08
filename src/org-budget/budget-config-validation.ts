/**
 * 組織キー予算の設定を保存してよいかの検査 (純関数)。 管理の API (B6) は、 ここが問題を 1 つでも返したら保存しない。
 *
 * - 負の値・整数でない値 (micro-USD・回数・同時数) を受けない。
 * - 必須の上限 (組織の段の月・子会社の会社の段の月) の欠け (CC-OKB-INV-03)。
 * - 取り置き: 子会社の会社の段の月の合計 + 本社と Cc 自身の取り置き ≦ 組織の段の月 (CC-OKB-INV-04)。
 *   組織の段はベンダーごとに持ち、 会社の段はベンダーをまたいで数えるので、 上限のある全部のベンダーで確かめる
 *   (子会社が 1 つのベンダーだけで上限を使い切っても、 本社と Cc 自身の分が残るように)。
 * - 会社の段の上限が組織の段の上限を超えない。 人の既定が会社の段の上限を超えない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §4 (CC-OKB-INV-03・04)・§7.1
 */
import { isValidLimitValue, type BudgetLimit } from "./budget-amount.js";
import type { PersonLimitDefaults } from "./budget-defaults.js";
import type { CompanyTierConfig, OrgTierConfig } from "./budget-limits.js";
import { isHeadOffice, type OrgBudgetVendor } from "./budget-tier.js";

export type BudgetConfigIssue =
  | { code: "invalid_value"; field: string }
  | { code: "org_month_missing"; vendor: OrgBudgetVendor }
  | { code: "company_month_missing"; companyId: string }
  | { code: "reserve_exceeded"; vendor: OrgBudgetVendor; subsidiaryMonthMicroUsd: number; reserveMicroUsd: number; orgMonthMicroUsd: number }
  | { code: "company_exceeds_org"; companyId: string; vendor: OrgBudgetVendor; period: "day" | "month" }
  | { code: "person_default_exceeds_company"; companyId: string; which: "verified" | "newcomer"; period: "day" | "month" };

export interface BudgetConfigSnapshot {
  orgs: readonly OrgTierConfig[];
  companies: readonly CompanyTierConfig[];
  /** 上限が必須の子会社 (受付を持つ子会社)。 */
  subsidiaryIds: readonly string[];
}

function limitIssues(limit: BudgetLimit, field: string): BudgetConfigIssue[] {
  const issues: BudgetConfigIssue[] = [];
  if (!isValidLimitValue(limit.microUsd)) issues.push({ code: "invalid_value", field: `${field}.microUsd` });
  if (!isValidLimitValue(limit.turns)) issues.push({ code: "invalid_value", field: `${field}.turns` });
  return issues;
}

function countIssue(value: number | null, field: string): BudgetConfigIssue[] {
  return isValidLimitValue(value) ? [] : [{ code: "invalid_value", field }];
}

/** a の USD の上限が b の USD の上限を超えるか (b に上限が無ければ超えない、 a に上限が無く b にあれば超える)。 */
function exceeds(a: BudgetLimit, b: BudgetLimit): boolean {
  if (b.microUsd === null) return false;
  return a.microUsd === null || a.microUsd > b.microUsd;
}

function valueIssues(snapshot: BudgetConfigSnapshot): BudgetConfigIssue[] {
  const issues: BudgetConfigIssue[] = [];
  for (const org of snapshot.orgs) {
    const at = `org.${org.vendor}`;
    issues.push(...limitIssues(org.day, `${at}.day`), ...limitIssues(org.month, `${at}.month`), ...countIssue(org.reserveMicroUsd, `${at}.reserveMicroUsd`));
  }
  for (const company of snapshot.companies) {
    const at = `company.${company.companyId}`;
    issues.push(...limitIssues(company.day, `${at}.day`), ...limitIssues(company.month, `${at}.month`));
    for (const [name, defaults] of [["verifiedPerson", company.verifiedPerson], ["newcomerPerson", company.newcomerPerson]] as const) {
      if (defaults) issues.push(...limitIssues(defaults.day, `${at}.${name}.day`), ...limitIssues(defaults.month, `${at}.${name}.month`));
    }
    if (company.session) issues.push(...limitIssues(company.session, `${at}.session`));
    issues.push(
      ...countIssue(company.maxSessions, `${at}.maxSessions`),
      ...countIssue(company.maxSessionsPerPerson, `${at}.maxSessionsPerPerson`),
      ...countIssue(company.maxNewRequestersPerDay, `${at}.maxNewRequestersPerDay`),
    );
  }
  return issues;
}

/** CC-OKB-INV-04 の検査 (1 つの組織の段)。 満たせば null。 */
export function checkOrgReserve(org: OrgTierConfig, companies: readonly CompanyTierConfig[]): BudgetConfigIssue | null {
  if (org.month.microUsd === null) return null;
  const subsidiaryMonthMicroUsd = companies
    .filter((company) => !isHeadOffice(company.companyId))
    .reduce((sum, company) => sum + (company.month.microUsd ?? 0), 0);
  if (subsidiaryMonthMicroUsd + org.reserveMicroUsd <= org.month.microUsd) return null;
  return { code: "reserve_exceeded", vendor: org.vendor, subsidiaryMonthMicroUsd, reserveMicroUsd: org.reserveMicroUsd, orgMonthMicroUsd: org.month.microUsd };
}

function personDefaultIssues(company: CompanyTierConfig): BudgetConfigIssue[] {
  const issues: BudgetConfigIssue[] = [];
  const entries: Array<["verified" | "newcomer", PersonLimitDefaults | null]> = [["verified", company.verifiedPerson], ["newcomer", company.newcomerPerson]];
  for (const [which, defaults] of entries) {
    if (!defaults) continue;
    if (exceeds(defaults.day, company.day)) issues.push({ code: "person_default_exceeds_company", companyId: company.companyId, which, period: "day" });
    if (exceeds(defaults.month, company.month)) issues.push({ code: "person_default_exceeds_company", companyId: company.companyId, which, period: "month" });
  }
  return issues;
}

/** 保存してよいか。 問題が無ければ空の配列。 */
export function validateBudgetConfig(snapshot: BudgetConfigSnapshot): BudgetConfigIssue[] {
  const values = valueIssues(snapshot);
  if (values.length > 0) return values;
  const issues: BudgetConfigIssue[] = [];
  for (const org of snapshot.orgs) {
    if (org.month.microUsd === null) issues.push({ code: "org_month_missing", vendor: org.vendor });
  }
  const companies = new Map(snapshot.companies.map((company) => [company.companyId, company]));
  for (const subsidiaryId of snapshot.subsidiaryIds) {
    if (isHeadOffice(subsidiaryId)) continue;
    if (companies.get(subsidiaryId)?.month.microUsd == null) issues.push({ code: "company_month_missing", companyId: subsidiaryId });
  }
  for (const org of snapshot.orgs) {
    const reserve = checkOrgReserve(org, snapshot.companies);
    if (reserve) issues.push(reserve);
    for (const company of snapshot.companies) {
      if (company.day.microUsd !== null && exceeds(company.day, org.day)) issues.push({ code: "company_exceeds_org", companyId: company.companyId, vendor: org.vendor, period: "day" });
      if (company.month.microUsd !== null && exceeds(company.month, org.month)) issues.push({ code: "company_exceeds_org", companyId: company.companyId, vendor: org.vendor, period: "month" });
    }
  }
  for (const company of snapshot.companies) issues.push(...personDefaultIssues(company));
  return issues;
}
