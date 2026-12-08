/**
 * 組織キー予算の段の識別 (純関数)。 段は組織 (ベンダーごと)・会社 (本社・各子会社)・枠 (人、 または Cc 自身)。
 * 段の鍵 (`org:anthropic`・`company:hq`・`person:<id>`・`self`) は保存の行と集計の行で共通に使う。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §3・§5.1
 */
import type { OrgKeyVendor } from "../cost/price-table.js";

export type OrgBudgetVendor = OrgKeyVendor;
export const ORG_BUDGET_VENDORS: readonly OrgBudgetVendor[] = ["anthropic", "openai"];

/** 本社の会社 ID。 子会社は subsidiaries の ID を使う。 */
export const HEAD_OFFICE_COMPANY_ID = "hq";

export type BudgetTier =
  | { kind: "org"; vendor: OrgBudgetVendor }
  | { kind: "company"; companyId: string }
  | { kind: "person"; personId: string }
  | { kind: "self" };

/** 予算を使う主体。 人は会社に属する。 Cc 自身は本社の段に入る (§5.1)。 */
export type BudgetSubject =
  | { kind: "person"; personId: string; companyId: string }
  | { kind: "self" };

/** 起動の種類。 人の段は相談 API の依頼者 (と組織自身の利用者の起動) だけが使う (CC-OKB-INV-11)。 */
export type OrgBudgetLaunchKind = "consult" | "self";

export function budgetTierKey(tier: BudgetTier): string {
  switch (tier.kind) {
    case "org": return `org:${tier.vendor}`;
    case "company": return `company:${tier.companyId}`;
    case "person": return `person:${tier.personId}`;
    case "self": return "self";
  }
}

export function parseBudgetTierKey(key: string): BudgetTier | null {
  if (key === "self") return { kind: "self" };
  const at = key.indexOf(":");
  if (at <= 0) return null;
  const kind = key.slice(0, at);
  const id = key.slice(at + 1);
  if (!id) return null;
  if (kind === "org") return (ORG_BUDGET_VENDORS as readonly string[]).includes(id) ? { kind: "org", vendor: id as OrgBudgetVendor } : null;
  if (kind === "company") return { kind: "company", companyId: id };
  if (kind === "person") return { kind: "person", personId: id };
  return null;
}

/** 受付の子会社 ID (無ければ本社) から会社 ID を決める。 */
export function companyIdOf(subsidiaryId: string | null | undefined): string {
  const id = subsidiaryId?.trim();
  return id ? id : HEAD_OFFICE_COMPANY_ID;
}

export function isHeadOffice(companyId: string): boolean {
  return companyId === HEAD_OFFICE_COMPANY_ID;
}

/** 主体の会社 ID。 Cc 自身は本社。 */
export function subjectCompanyId(subject: BudgetSubject): string {
  return subject.kind === "person" ? subject.companyId : HEAD_OFFICE_COMPANY_ID;
}

/** 1 回の呼び出しが数えられる段 (組織 → 会社 → 枠 の順)。 */
export function subjectTiers(subject: BudgetSubject, vendor: OrgBudgetVendor): BudgetTier[] {
  return [
    { kind: "org", vendor },
    { kind: "company", companyId: subjectCompanyId(subject) },
    subject.kind === "person" ? { kind: "person", personId: subject.personId } : { kind: "self" },
  ];
}
