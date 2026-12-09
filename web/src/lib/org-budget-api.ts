/**
 * 組織キー予算の管理の口 (`/v1/admin/budgets/*`) のクライアント (backend `src/api/org-budgets.ts`)。
 *
 * 読み出しを含めて全部の口に管理トークンを付ける (CC-OKB-INV-09)。 無い・違うと返されたら入力を求めて 1 度だけ送り直す
 * (`sendWithAdminToken`)。 失敗は `OrgBudgetApiError` にして、 保存の 400 で返る問題の一覧 (`issues`・`detail`) を画面へ渡す。
 * 金額は USD、 回数は整数で、 null は「上限なし」。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1 (B7)
 */
import { sendWithAdminToken } from "./admin-token.js";

const BASE = "/v1/admin/budgets";

export type OkbVendor = "anthropic" | "openai";
export const OKB_VENDORS: readonly OkbVendor[] = ["anthropic", "openai"];

export interface OkbLimit { usd: number | null; turns: number | null }
export interface OkbAmount { usd: number; turns: number }
export interface OkbPeriodUsage { settled: OkbAmount; reserved: OkbAmount }
export interface OkbUsage { day: OkbPeriodUsage; month: OkbPeriodUsage }
export interface OkbDefaults { day: OkbLimit; month: OkbLimit }

export interface OkbOrgConfig { day: OkbLimit; month: OkbLimit; reserve_usd: number }
export interface OkbOrg { vendor: OkbVendor; config: OkbOrgConfig | null; usage: OkbUsage; reserve_ok: boolean }

export interface OkbCompanyConfig {
  day: OkbLimit;
  month: OkbLimit;
  session: OkbLimit | null;
  verified_person: OkbDefaults | null;
  newcomer_person: OkbDefaults | null;
  max_sessions: number | null;
  max_sessions_per_person: number | null;
  max_new_requesters_per_day: number | null;
}
export interface OkbCompany {
  company_id: string;
  name: string;
  head_office: boolean;
  /** 子会社の会社の段の月が無い (組織キーでは呼ばない。 CC-OKB-INV-03)。 */
  required_missing: boolean;
  config: OkbCompanyConfig | null;
  usage: OkbUsage;
  /** 組織キーで動いているセッションの数と、 同時セッション上限 (持ち主の判断 D8)。 */
  sessions?: OkbCompanySessions;
}

/** 会社の同時セッション。 数えるのは組織キーのセッションだけ。 max が null なら上限なし。 */
export interface OkbCompanySessions {
  active: number;
  max: number | null;
  max_per_person: number | null;
  reached: boolean;
}

export interface OkbSelf { config: { day: OkbLimit; month: OkbLimit } | null; usage: OkbUsage }

export interface OkbOverride { day: OkbLimit | null; month: OkbLimit | null; session: OkbLimit | null }
export interface OkbPerson {
  id: string;
  company_id: string;
  display_name: string;
  verified: boolean;
  link_count: number;
  created_at: number;
  last_used_at: number;
  override: OkbOverride | null;
  /** 上書き・確認済み・会社の既定を解決した上限。 */
  limits: OkbOverride;
  usage: OkbUsage;
}
export interface OkbLink { id: string; platform: "discord" | "slack"; key_version: number; created_at: number }

export interface OkbLedgerEntry {
  id: string;
  at: number;
  session_id: string | null;
  launch_kind: string;
  vendor: string;
  model: string;
  company_tier: string;
  subject_tier: string;
  input_tokens: number;
  output_tokens: number;
  cache_read_tokens: number;
  cache_write_tokens: number;
  web_search_requests: number;
  web_fetch_requests: number;
  usd: number;
  turns: number;
  estimated: boolean;
  price_version: string;
}
export interface OkbRefusal {
  id: number;
  reason: string;
  stage: string;
  tier_key: string | null;
  company_id: string | null;
  session_id: string | null;
  count: number;
  first_at: number;
  last_at: number;
}
export interface OkbAdminLogEntry { id: number; at: number; action: string; target: string; before: unknown; after: unknown; reason: string }
export interface OkbPage { total: number; limit: number; offset: number }

export interface OkbStop { stopped: boolean; reason: string; updated_at: number | null }

export type OkbKeyState = "active" | "retiring" | "retired" | "leaked";
export interface OkbKey { version: number; state: OkbKeyState | null; loaded: boolean; link_count: number }
export interface OkbKeys { keys: OkbKey[]; write_version: number | null; missing_versions: number[] }

/** 保存のときに断られた理由 (backend `src/org-budget/budget-config-validation.ts` の BudgetConfigIssue)。 */
export type OkbIssue =
  | { code: "invalid_value"; field: string }
  | { code: "org_month_missing"; vendor: OkbVendor }
  | { code: "company_month_missing"; companyId: string }
  | { code: "reserve_exceeded"; vendor: OkbVendor; subsidiaryMonthMicroUsd: number; reserveMicroUsd: number; orgMonthMicroUsd: number }
  | { code: "company_exceeds_org"; companyId: string; vendor: OkbVendor; period: "day" | "month" }
  | { code: "person_default_exceeds_company"; companyId: string; which: "verified" | "newcomer"; period: "day" | "month" };

/** 本文の形の検査 (zod の flatten) で断られたときの中身。 */
export interface OkbBodyDetail { formErrors?: string[]; fieldErrors?: Record<string, string[] | undefined> }

export class OrgBudgetApiError extends Error {
  constructor(
    readonly status: number,
    readonly code: string,
    readonly issues: OkbIssue[] = [],
    readonly detail: OkbBodyDetail | null = null,
  ) {
    super(`${status} ${code}`);
    this.name = "OrgBudgetApiError";
  }
}

type Method = "GET" | "PUT" | "POST" | "DELETE";

async function call<T>(method: Method, path: string, body?: unknown): Promise<T> {
  const response = await sendWithAdminToken((adminHeaders) => fetch(`${BASE}${path}`, {
    method,
    headers: { ...(body === undefined ? {} : { "content-type": "application/json" }), ...adminHeaders },
    ...(body === undefined ? {} : { body: JSON.stringify(body) }),
  }));
  const json = await response.json().catch(() => null) as Record<string, unknown> | null;
  if (!response.ok) {
    throw new OrgBudgetApiError(
      response.status,
      typeof json?.error === "string" ? json.error : "request_failed",
      Array.isArray(json?.issues) ? json.issues as OkbIssue[] : [],
      json?.detail && typeof json.detail === "object" ? json.detail as OkbBodyDetail : null,
    );
  }
  return (json ?? {}) as T;
}

const query = (params: Record<string, string | number | null | undefined>): string => {
  const search = new URLSearchParams();
  for (const [key, value] of Object.entries(params)) if (value !== null && value !== undefined && value !== "") search.set(key, String(value));
  const text = search.toString();
  return text ? `?${text}` : "";
};
const seg = encodeURIComponent;

export interface PageQuery { limit: number; offset: number }

export const orgBudgetApi = {
  orgs: () => call<{ orgs: OkbOrg[] }>("GET", "/org"),
  putOrg: (vendor: OkbVendor, body: OkbOrgConfig & { reason: string }) => call<{ ok: true }>("PUT", `/org/${seg(vendor)}`, body),
  companies: () => call<{ companies: OkbCompany[] }>("GET", "/companies"),
  putCompany: (companyId: string, body: OkbCompanyConfig & { reason: string }) => call<{ ok: true }>("PUT", `/companies/${seg(companyId)}`, body),
  self: () => call<OkbSelf>("GET", "/self"),
  putSelf: (body: { day: OkbLimit; month: OkbLimit; reason: string }) => call<{ ok: true }>("PUT", "/self", body),
  people: (input: PageQuery & { companyId: string | null }) =>
    call<{ people: OkbPerson[] } & OkbPage>("GET", `/people${query({ company_id: input.companyId, limit: input.limit, offset: input.offset })}`),
  putPersonLimits: (personId: string, body: { override?: Partial<Record<"day" | "month" | "session", OkbLimit>> | null; verified?: boolean; display_name?: string; reason: string }) =>
    call<{ ok: true }>("PUT", `/people/${seg(personId)}/limits`, body),
  /** 本人から残りを聞かれたときに、 その人の行を ID で探す (§7.2・D7)。 ID は本文でだけ送る (URL に載せない)。 */
  lookupPeople: (body: { platform: OkbLink["platform"]; requester_id: string }) =>
    call<{ ok: true; people: OkbPerson[]; missing_versions: number[] }>("POST", "/people/lookup", body),
  personLinks: (personId: string) => call<{ links: OkbLink[] }>("GET", `/people/${seg(personId)}/links`),
  splitLink: (personId: string, linkId: string, reason: string) =>
    call<{ ok: true; person_id: string }>("POST", `/people/${seg(personId)}/links/${seg(linkId)}/split`, { reason }),
  merge: (body: { from: string; into: string; reason: string }) => call<{ ok: true }>("POST", "/people/merge", body),
  ledger: (input: PageQuery & { companyId?: string | null }) =>
    call<{ entries: OkbLedgerEntry[] } & OkbPage>("GET", `/ledger${query({ company_id: input.companyId, limit: input.limit, offset: input.offset })}`),
  refusals: (input: PageQuery) => call<{ refusals: OkbRefusal[] } & OkbPage>("GET", `/refusals${query({ limit: input.limit, offset: input.offset })}`),
  adminLog: (input: PageQuery) => call<{ entries: OkbAdminLogEntry[] } & OkbPage>("GET", `/log${query({ limit: input.limit, offset: input.offset })}`),
  stop: () => call<OkbStop>("GET", "/stop"),
  putStop: (body: { stopped: boolean; reason: string }) => call<{ ok: true }>("PUT", "/stop", body),
  hmacKeys: () => call<OkbKeys>("GET", "/hmac-keys"),
  setHmacKeyState: (body: { version: number; state: OkbKeyState; reason: string; force?: boolean }) => call<{ ok: true }>("POST", "/hmac-keys", body),
};

export type OrgBudgetClient = typeof orgBudgetApi;
