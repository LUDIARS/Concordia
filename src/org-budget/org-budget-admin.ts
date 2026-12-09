/**
 * 組織キー予算の管理の口 (port)。 持ち主が WebUI から上限・人の行・停止スイッチ・鍵の版を扱う (§7.1)。
 * HTTP の口 (src/api/org-budgets.ts) はこの口だけを使い、 表を直接読み書きしない。
 *
 * - 保存のときは validateBudgetConfig (と、 その中の checkOrgReserve) で検査し、 問題が 1 つでもあれば保存しない。
 * - 操作は org_budget_admin_log に残す (時刻・種類・対象・前後の値・理由)。 生の platform ID と本文は書かない。
 * - 費用は micro-USD のまま扱う (USD への変換は HTTP の口)。 Promise を返すのは、 保存の口と同じく Postgres の実装 (B12) に差し替えるため。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1・§7.3・§10.2
 */
import type { BudgetAmount } from "./budget-amount.js";
import type { BudgetConfigIssue } from "./budget-config-validation.js";
import type { CompanyTierConfig, OrgTierConfig, PersonLimitOverride, PersonLimits, SelfTierConfig } from "./budget-limits.js";
import type { OrgBudgetVendor } from "./budget-tier.js";
import type { HmacKeyState, RequesterPlatform } from "./requester-hmac.js";

/** 段の今日・今月の使用 (精算済みと予約中)。 */
export interface TierUsageView {
  day: { settled: BudgetAmount; reserved: BudgetAmount };
  month: { settled: BudgetAmount; reserved: BudgetAmount };
}

export interface OrgView {
  vendor: OrgBudgetVendor;
  config: OrgTierConfig | null;
  usage: TierUsageView;
  /** CC-OKB-INV-04 の検査の結果 (満たせば null)。 */
  reserveIssue: BudgetConfigIssue | null;
}

export interface CompanyView {
  companyId: string;
  name: string;
  headOffice: boolean;
  /** 子会社の会社の段の月が無い (組織キーで呼ばない。 CC-OKB-INV-03)。 */
  requiredMissing: boolean;
  config: CompanyTierConfig | null;
  usage: TierUsageView;
}

export interface PersonView {
  id: string;
  companyId: string;
  displayName: string;
  verified: boolean;
  linkCount: number;
  createdAt: number;
  lastUsedAt: number;
  override: PersonLimitOverride | null;
  /** 上書き・確認済み・会社の既定を解決した上限。 */
  limits: PersonLimits;
  usage: TierUsageView;
}

export interface PeopleLookupView {
  people: PersonView[];
  /** 照合すべきなのに鍵が読み込まれていない版。 1 つでもあれば、 その版で書いた行は見つからない (見つからない = 無い、 とは言えない)。 */
  missingVersions: number[];
}

export interface PersonLinkView {
  id: string;
  platform: RequesterPlatform;
  keyVersion: number;
  createdAt: number;
}

export interface HmacKeyView {
  version: number;
  state: HmacKeyState | null;
  /** この管制に鍵が読み込まれているか (鍵の値は返さない)。 */
  loaded: boolean;
  linkCount: number;
}

export interface Paged<T> {
  rows: T[];
  total: number;
}

export interface PageInput {
  limit: number;
  offset: number;
}

export type AdminWriteResult<T extends object = object> =
  | ({ ok: true } & T)
  | { ok: false; error: AdminWriteError; issues?: BudgetConfigIssue[] };

export type AdminWriteError =
  | "invalid_config"
  | "company_not_found"
  | "person_not_found"
  | "link_not_found"
  | "invalid_requester_id"
  | "requester_key_unavailable"
  | "already_linked"
  | "merge_same_person"
  | "merge_company_mismatch"
  | "last_link"
  | "key_version_not_found"
  | "key_not_loaded"
  | "invalid_key_transition"
  | "key_version_in_use";

export interface PersonLimitsPatch {
  /** 省けば変えない。 null で上書きを消す。 */
  override?: PersonLimitOverride | null;
  /** 確認済みへの引き上げ (false で戻す)。 */
  verified?: boolean;
  /** 持ち主が付ける表示名。 */
  displayName?: string;
}

export interface OrgBudgetAdmin {
  orgs(nowMs: number): Promise<OrgView[]>;
  putOrg(input: { nowMs: number; config: OrgTierConfig; reason: string }): Promise<AdminWriteResult>;
  companies(nowMs: number): Promise<CompanyView[]>;
  putCompany(input: { nowMs: number; config: CompanyTierConfig; reason: string }): Promise<AdminWriteResult>;
  self(nowMs: number): Promise<{ config: SelfTierConfig | null; usage: TierUsageView }>;
  putSelf(input: { nowMs: number; config: SelfTierConfig; reason: string }): Promise<AdminWriteResult>;
  people(input: PageInput & { nowMs: number; companyId: string | null }): Promise<Paged<PersonView>>;
  personLinks(personId: string): Promise<PersonLinkView[] | null>;
  /**
   * 本人から残りを聞かれた持ち主が、 その人の行を探す (§7.2・D7)。 受けた ID は照合に使える全部の版で HMAC にして引くだけで、
   * 表にも管理の記録にも書かない (CC-OKB-INV-07)。 会社ごとに行が分かれるので、 0 行以上を返す。
   */
  findPeopleByRequester(input: { nowMs: number; platform: RequesterPlatform; requesterId: string }): Promise<AdminWriteResult<PeopleLookupView>>;
  putPersonLimits(input: { nowMs: number; personId: string; patch: PersonLimitsPatch; reason: string }): Promise<AdminWriteResult>;
  /** 受付が確かめた ID を HMAC にしてひも付ける (生の ID は保存しない)。 */
  addLink(input: { nowMs: number; personId: string; platform: RequesterPlatform; requesterId: string; reason: string }): Promise<AdminWriteResult<{ linkId: string }>>;
  removeLink(input: { nowMs: number; personId: string; linkId: string; reason: string }): Promise<AdminWriteResult>;
  /** ひも付け 1 つを新しい行へ分ける。 */
  splitLink(input: { nowMs: number; personId: string; linkId: string; reason: string }): Promise<AdminWriteResult<{ personId: string }>>;
  /** 行をまとめる (from のひも付け・使用を into へ移し、 from を消す)。 */
  merge(input: { nowMs: number; from: string; into: string; reason: string }): Promise<AdminWriteResult>;
  ledger(input: PageInput & { sinceMs: number | null; companyId: string | null }): Promise<Paged<LedgerView>>;
  refusals(input: PageInput & { sinceMs: number | null }): Promise<Paged<RefusalView>>;
  adminLog(input: PageInput): Promise<Paged<AdminLogView>>;
  stop(): Promise<{ stopped: boolean; reason: string; updatedAt: number | null }>;
  putStop(input: { nowMs: number; stopped: boolean; reason: string }): Promise<AdminWriteResult>;
  hmacKeys(): Promise<{ keys: HmacKeyView[]; writeVersion: number | null; missingVersions: number[] }>;
  setHmacKeyState(input: { nowMs: number; version: number; state: HmacKeyState; reason: string; force: boolean }): Promise<AdminWriteResult>;
}

export interface LedgerView {
  id: string;
  at: number;
  sessionId: string | null;
  launchKind: string;
  vendor: string;
  model: string;
  companyTier: string;
  subjectTier: string;
  inputTokens: number;
  outputTokens: number;
  cacheReadTokens: number;
  cacheWriteTokens: number;
  webSearchRequests: number;
  webFetchRequests: number;
  microUsd: number;
  turns: number;
  estimated: boolean;
  priceVersion: string;
}

export interface RefusalView {
  id: number;
  reason: string;
  stage: string;
  tierKey: string | null;
  companyId: string | null;
  sessionId: string | null;
  count: number;
  firstAt: number;
  lastAt: number;
}

export interface AdminLogView {
  id: number;
  at: number;
  action: string;
  target: string;
  before: unknown;
  after: unknown;
  reason: string;
}
