/**
 * 組織キー予算の上限の解決 (純関数)。 保存された設定 (組織・会社・人・Cc 自身) と初期値から、 1 回の呼び出しが数えられる
 * 各段の日・月・セッションの上限を決める。 必須の上限が欠けていれば解決せず、 欠けたものを返す (CC-OKB-INV-03、 fail-closed)。
 *
 * - 必須: 組織の段の月の USD (ベンダーごと)・子会社の会社の段の月の USD・人の月の既定の USD。
 * - 人の上限: 人ごとの上書き > 確認済みなら会社の既定 (確認済み) > 新しい依頼者の低い既定。 会社の既定が無ければ初期値。
 * - 本社の会社の段の上限は任意 (無ければ組織の段で抑える)。 Cc 自身の枠も任意。
 * - セッションの上限は人の枠だけに付く (Cc 自身のワンショットはセッションを持たない)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §4 (CC-OKB-INV-03)・§5.1・§5.4
 */
import { NO_LIMIT, type BudgetLimit } from "./budget-amount.js";
import { ORG_BUDGET_DEFAULTS, type PersonLimitDefaults } from "./budget-defaults.js";
import { isHeadOffice, subjectCompanyId, subjectTiers, type BudgetSubject, type BudgetTier, type OrgBudgetVendor } from "./budget-tier.js";

/** 組織の段 (ベンダーごと)。 */
export interface OrgTierConfig {
  vendor: OrgBudgetVendor;
  day: BudgetLimit;
  month: BudgetLimit;
  /** 子会社の上限の合計の外に残す、 本社と Cc 自身の分 (月の micro-USD)。 */
  reserveMicroUsd: number;
}

/** 会社の段と、 その会社の人の既定。 null の項目は初期値 (§5.4) を使う。 */
export interface CompanyTierConfig {
  companyId: string;
  day: BudgetLimit;
  month: BudgetLimit;
  verifiedPerson: PersonLimitDefaults | null;
  newcomerPerson: PersonLimitDefaults | null;
  session: BudgetLimit | null;
  /** 会社の同時セッション数の上限 (組織キーのセッションだけ)。 null は上限なし。 */
  maxSessions: number | null;
  maxSessionsPerPerson: number | null;
  maxNewRequestersPerDay: number | null;
}

/** 人ごとの上書き。 項目ごとに、 無ければ既定を使う。 */
export interface PersonLimitOverride {
  day?: BudgetLimit;
  month?: BudgetLimit;
  session?: BudgetLimit;
}

export interface PersonBudgetConfig {
  personId: string;
  companyId: string;
  /** 持ち主が相談の様子を見て、 会社の既定へ上げた印 (年齢・身元の推定ではない)。 */
  verified: boolean;
  override: PersonLimitOverride | null;
}

/** Cc 自身の枠 (任意)。 */
export interface SelfTierConfig {
  day: BudgetLimit;
  month: BudgetLimit;
}

export interface ResolvedTierLimits {
  tier: BudgetTier;
  day: BudgetLimit;
  month: BudgetLimit;
  /** セッションの上限。 段がセッションを持たなければ null。 */
  session: BudgetLimit | null;
}

export type RequiredLimit =
  | { kind: "org_month"; vendor: OrgBudgetVendor }
  | { kind: "company_month"; companyId: string }
  | { kind: "person_month"; personId: string };

export type LimitResolution =
  | { ok: true; tiers: ResolvedTierLimits[] }
  | { ok: false; missing: RequiredLimit[] };

export interface PersonLimits {
  day: BudgetLimit;
  month: BudgetLimit;
  session: BudgetLimit;
}

/** 人の上限 (上書き > 確認済みの既定 > 新しい依頼者の低い既定)。 */
export function resolvePersonLimits(company: CompanyTierConfig | null, person: PersonBudgetConfig): PersonLimits {
  const defaults = person.verified
    ? company?.verifiedPerson ?? ORG_BUDGET_DEFAULTS.verifiedPerson
    : company?.newcomerPerson ?? ORG_BUDGET_DEFAULTS.newcomerPerson;
  return {
    day: person.override?.day ?? defaults.day,
    month: person.override?.month ?? defaults.month,
    session: person.override?.session ?? company?.session ?? ORG_BUDGET_DEFAULTS.session,
  };
}

/** 新しい依頼者 (まだ持ち主が確かめていない人) の設定。 */
export function newcomerPersonConfig(personId: string, companyId: string): PersonBudgetConfig {
  return { personId, companyId, verified: false, override: null };
}

/** 会社の「1 日に新しく作る依頼者」の上限。 */
export function maxNewRequestersPerDay(company: CompanyTierConfig | null, companyId: string): number {
  if (company?.maxNewRequestersPerDay != null) return company.maxNewRequestersPerDay;
  return isHeadOffice(companyId)
    ? ORG_BUDGET_DEFAULTS.maxNewRequestersPerDay.headOffice
    : ORG_BUDGET_DEFAULTS.maxNewRequestersPerDay.subsidiary;
}

/** 人ごとの同時セッション数の上限。 */
export function maxSessionsPerPerson(company: CompanyTierConfig | null): number {
  return company?.maxSessionsPerPerson ?? ORG_BUDGET_DEFAULTS.maxSessionsPerPerson;
}

/** 1 回の呼び出しが数えられる各段の上限を決める。 必須の上限が 1 つでも欠ければ解決しない。 */
export function resolveSubjectLimits(input: {
  vendor: OrgBudgetVendor;
  subject: BudgetSubject;
  org: OrgTierConfig | null;
  company: CompanyTierConfig | null;
  /** 人の主体のとき、 その人の設定。 無ければ新しい依頼者として扱う。 */
  person: PersonBudgetConfig | null;
  self: SelfTierConfig | null;
}): LimitResolution {
  const { vendor, subject, org, company } = input;
  const companyId = subjectCompanyId(subject);
  const missing: RequiredLimit[] = [];
  const orgConfig = org && org.vendor === vendor && org.month.microUsd !== null ? org : null;
  if (!orgConfig) missing.push({ kind: "org_month", vendor });
  if (company && company.companyId !== companyId) throw new Error(`company config ${company.companyId} does not match subject company ${companyId}`);
  if (!isHeadOffice(companyId) && (!company || company.month.microUsd === null)) missing.push({ kind: "company_month", companyId });
  let personLimits: PersonLimits | null = null;
  if (subject.kind === "person") {
    const person = input.person ?? newcomerPersonConfig(subject.personId, companyId);
    if (person.personId !== subject.personId) throw new Error(`person config ${person.personId} does not match subject ${subject.personId}`);
    personLimits = resolvePersonLimits(company, person);
    if (personLimits.month.microUsd === null) missing.push({ kind: "person_month", personId: subject.personId });
  }
  if (!orgConfig || missing.length > 0) return { ok: false, missing };

  const [orgTier, companyTier, ownTier] = subjectTiers(subject, vendor) as [BudgetTier, BudgetTier, BudgetTier];
  const tiers: ResolvedTierLimits[] = [
    { tier: orgTier, day: orgConfig.day, month: orgConfig.month, session: null },
    { tier: companyTier, day: company?.day ?? NO_LIMIT, month: company?.month ?? NO_LIMIT, session: null },
    personLimits
      ? { tier: ownTier, day: personLimits.day, month: personLimits.month, session: personLimits.session }
      : { tier: ownTier, day: input.self?.day ?? NO_LIMIT, month: input.self?.month ?? NO_LIMIT, session: null },
  ];
  return { ok: true, tiers };
}
