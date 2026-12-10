/**
 * /v1/admin/budgets — 組織キー予算の持ち主の口 (spec/feature/org-key-budget.md §7.1)。
 *
 * - 読み出しを含めて全部の口に管理トークン (`x-concordia-admin-token`) を求める (CC-OKB-INV-09)。 無ければ 401、 違えば 403、
 *   Cc 側が未設定なら 403。
 * - 金額は USD で受け、 USD で返す (保存は micro-USD)。 数値は WebUI だけで見せる (J4)。 Discord・Slack へは出さない。
 * - 生の platform ID はひも付けを足すとき・人の行を探すとき (§7.2・D7) の本文でだけ受け、 HMAC にする。 応答・管理の記録には出さない (CC-OKB-INV-07)。
 * - キー (組織名義の API キー・HMAC の鍵) の値は、 どの応答にも出さない (CC-OKB-INV-09)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1・§7.2・§7.3
 */
import { Hono, type Context } from "hono";
import { bodyLimit } from "hono/body-limit";
import { z } from "zod";
import type { AdminActorGuard } from "./admin-actor-guard.js";
import { microUsdToUsd, usdToMicroUsd, type BudgetAmount, type BudgetLimit } from "../org-budget/budget-amount.js";
import type { PersonLimitDefaults } from "../org-budget/budget-defaults.js";
import type { CompanyTierConfig, PersonLimitOverride } from "../org-budget/budget-limits.js";
import { ORG_BUDGET_VENDORS, type OrgBudgetVendor } from "../org-budget/budget-tier.js";
import type { AdminWriteError, AdminWriteResult, OrgBudgetAdmin, PersonView, TierUsageView } from "../org-budget/org-budget-admin.js";
import { buildOrgKeySessionCapRows } from "../org-budget/org-key-session-caps.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface OrgBudgetsApiDeps {
  admin: OrgBudgetAdmin;
  authorize: AdminActorGuard;
  /**
   * 会社 ID ごとの、 組織キーで動いているセッションの数 (同時セッション上限と並べて出す。 持ち主の判断 D8)。
   * 未注入なら 0 として出す。
   */
  activeSessionsByCompany?: () => Awaitable<ReadonlyMap<string, number>>;
  nowMs?: () => number;
}

const MAX_USD = 1_000_000;
const MAX_COUNT = 1_000_000_000;
const DEFAULT_PAGE = 50;
const MAX_PAGE = 200;

const Usd = z.number().finite().min(0).max(MAX_USD).nullable();
const Count = z.number().int().min(0).max(MAX_COUNT).nullable();
const Limit = z.object({ usd: Usd, turns: Count }).strict();
const Defaults = z.object({ day: Limit, month: Limit }).strict();
const Reason = z.string().max(500).default("");

const OrgBody = z.object({ day: Limit, month: Limit, reserve_usd: z.number().finite().min(0).max(MAX_USD), reason: Reason }).strict();
const CompanyBody = z.object({
  day: Limit,
  month: Limit,
  session: Limit.nullable().default(null),
  verified_person: Defaults.nullable().default(null),
  newcomer_person: Defaults.nullable().default(null),
  max_sessions: Count.default(null),
  max_sessions_per_person: Count.default(null),
  max_new_requesters_per_day: Count.default(null),
  reason: Reason,
}).strict();
const SelfBody = z.object({ day: Limit, month: Limit, reason: Reason }).strict();
const PersonLimitsBody = z.object({
  override: z.object({ day: Limit.optional(), month: Limit.optional(), session: Limit.optional() }).strict().nullable().optional(),
  verified: z.boolean().optional(),
  display_name: z.string().max(100).optional(),
  reason: Reason,
}).strict();
const LinkBody = z.object({ platform: z.enum(["discord", "slack"]), requester_id: z.string().trim().min(1).max(64), reason: Reason }).strict();
const LookupBody = z.object({ platform: z.enum(["discord", "slack"]), requester_id: z.string().trim().min(1).max(64) }).strict();
const ReasonBody = z.object({ reason: Reason }).strict();
const MergeBody = z.object({ from: z.string().trim().min(1).max(80), into: z.string().trim().min(1).max(80), reason: Reason }).strict();
const StopBody = z.object({ stopped: z.boolean(), reason: Reason }).strict();
const KeyBody = z.object({
  version: z.number().int().positive(),
  state: z.enum(["active", "retiring", "retired", "leaked"]),
  reason: Reason,
  force: z.boolean().default(false),
}).strict();

const ERROR_STATUS: Record<AdminWriteError, 400 | 404 | 409 | 503> = {
  invalid_config: 400,
  company_not_found: 404,
  person_not_found: 404,
  link_not_found: 404,
  invalid_requester_id: 400,
  requester_key_unavailable: 503,
  already_linked: 409,
  merge_same_person: 400,
  merge_company_mismatch: 409,
  last_link: 409,
  key_version_not_found: 404,
  key_not_loaded: 409,
  invalid_key_transition: 409,
  key_version_in_use: 409,
};

const limitIn = (limit: z.infer<typeof Limit>): BudgetLimit => ({ microUsd: limit.usd === null ? null : usdToMicroUsd(limit.usd), turns: limit.turns });
const defaultsIn = (value: z.infer<typeof Defaults> | null): PersonLimitDefaults | null => (value ? { day: limitIn(value.day), month: limitIn(value.month) } : null);
const usd = (microUsd: number | null): number | null => (microUsd === null ? null : microUsdToUsd(microUsd));
const limitOut = (limit: BudgetLimit | null | undefined) => (limit ? { usd: usd(limit.microUsd), turns: limit.turns } : null);
const amountOut = (amount: BudgetAmount) => ({ usd: microUsdToUsd(amount.microUsd), turns: amount.turns });
const usageOut = (usage: TierUsageView) => ({
  day: { settled: amountOut(usage.day.settled), reserved: amountOut(usage.day.reserved) },
  month: { settled: amountOut(usage.month.settled), reserved: amountOut(usage.month.reserved) },
});
const defaultsOut = (value: PersonLimitDefaults | null) => (value ? { day: limitOut(value.day), month: limitOut(value.month) } : null);
const overrideOut = (value: PersonLimitOverride | null) => (value ? { day: limitOut(value.day), month: limitOut(value.month), session: limitOut(value.session) } : null);

const personOut = (person: PersonView) => ({
  id: person.id, company_id: person.companyId, display_name: person.displayName, verified: person.verified, link_count: person.linkCount,
  created_at: person.createdAt, last_used_at: person.lastUsedAt, override: overrideOut(person.override),
  limits: { day: limitOut(person.limits.day), month: limitOut(person.limits.month), session: limitOut(person.limits.session) },
  usage: usageOut(person.usage),
});

function companyOut(config: CompanyTierConfig | null) {
  if (!config) return null;
  return {
    day: limitOut(config.day), month: limitOut(config.month), session: limitOut(config.session),
    verified_person: defaultsOut(config.verifiedPerson), newcomer_person: defaultsOut(config.newcomerPerson),
    max_sessions: config.maxSessions, max_sessions_per_person: config.maxSessionsPerPerson, max_new_requesters_per_day: config.maxNewRequestersPerDay,
  };
}

function pageOf(c: Context): { limit: number; offset: number } {
  const limit = Number(c.req.query("limit"));
  const offset = Number(c.req.query("offset"));
  return {
    limit: Number.isInteger(limit) && limit > 0 ? Math.min(limit, MAX_PAGE) : DEFAULT_PAGE,
    offset: Number.isInteger(offset) && offset > 0 ? offset : 0,
  };
}

function sinceOf(c: Context): number | null {
  const since = Number(c.req.query("since"));
  return Number.isFinite(since) && since > 0 ? since : null;
}

async function parseBody<T extends z.ZodTypeAny>(c: Context, schema: T): Promise<{ ok: true; data: z.infer<T> } | { ok: false; response: Response }> {
  const parsed = schema.safeParse(await c.req.json().catch(() => null));
  if (parsed.success) return { ok: true, data: parsed.data };
  return { ok: false, response: c.json({ error: "invalid_body", detail: parsed.error.flatten() }, 400) };
}

function writeResponse<T extends object>(c: Context, result: AdminWriteResult<T>, okBody: (result: T) => object = () => ({})): Response {
  if (result.ok) {
    const { ok: _ok, ...rest } = result as { ok: true } & T;
    return c.json({ ok: true, ...okBody(rest as T) });
  }
  return c.json({ error: result.error, ...(result.issues ? { issues: result.issues } : {}) }, ERROR_STATUS[result.error]);
}

function isVendor(value: string): value is OrgBudgetVendor {
  return (ORG_BUDGET_VENDORS as readonly string[]).includes(value);
}

export function orgBudgetsRouter(deps: OrgBudgetsApiDeps): Hono {
  const app = new Hono();
  const now = deps.nowMs ?? (() => Date.now());
  const admin = deps.admin;
  // 読み出しを含めて管理トークンを求める (CC-OKB-INV-09)。
  app.use("*", deps.authorize);
  app.use("*", bodyLimit({ maxSize: 16 * 1024 }));

  const orgOut = async () => (await admin.orgs(now())).map((org) => ({
    vendor: org.vendor,
    config: org.config ? { day: limitOut(org.config.day), month: limitOut(org.config.month), reserve_usd: microUsdToUsd(org.config.reserveMicroUsd) } : null,
    usage: usageOut(org.usage),
    reserve_ok: org.reserveIssue === null,
  }));

  app.get("/org", async (c) => c.json({ orgs: await orgOut() }));
  app.get("/org/:vendor", async (c) => {
    const org = (await orgOut()).find((entry) => entry.vendor === c.req.param("vendor"));
    return org ? c.json(org) : c.json({ error: "vendor_not_found" }, 404);
  });
  app.put("/org/:vendor", async (c) => {
    const vendor = c.req.param("vendor");
    if (!isVendor(vendor)) return c.json({ error: "vendor_not_found" }, 404);
    const body = await parseBody(c, OrgBody);
    if (!body.ok) return body.response;
    const { day, month, reserve_usd, reason } = body.data;
    return writeResponse(c, await admin.putOrg({
      nowMs: now(), reason, config: { vendor, day: limitIn(day), month: limitIn(month), reserveMicroUsd: usdToMicroUsd(reserve_usd) },
    }));
  });

  const companiesOut = async () => {
    const companies = await admin.companies(now());
    // 同時セッション: 組織キーのセッションだけを数え、 会社の段の上限と並べる (spec §6.1 の 5・D8)。
    const caps = new Map(buildOrgKeySessionCapRows({ companies, active: (await deps.activeSessionsByCompany?.()) ?? new Map() })
      .map((row) => [row.company_id, row]));
    return companies.map((company) => {
      const cap = caps.get(company.companyId);
      return {
        company_id: company.companyId, name: company.name, head_office: company.headOffice, required_missing: company.requiredMissing,
        config: companyOut(company.config), usage: usageOut(company.usage),
        sessions: { active: cap?.active ?? 0, max: cap?.max ?? null, max_per_person: cap?.max_per_person ?? null, reached: cap?.reached ?? false },
      };
    });
  };
  app.get("/companies", async (c) => c.json({ companies: await companiesOut() }));
  app.get("/companies/:companyId", async (c) => {
    const company = (await companiesOut()).find((entry) => entry.company_id === c.req.param("companyId"));
    return company ? c.json(company) : c.json({ error: "company_not_found" }, 404);
  });
  app.put("/companies/:companyId", async (c) => {
    const body = await parseBody(c, CompanyBody);
    if (!body.ok) return body.response;
    const data = body.data;
    return writeResponse(c, await admin.putCompany({
      nowMs: now(), reason: data.reason,
      config: {
        companyId: c.req.param("companyId"), day: limitIn(data.day), month: limitIn(data.month), session: data.session ? limitIn(data.session) : null,
        verifiedPerson: defaultsIn(data.verified_person), newcomerPerson: defaultsIn(data.newcomer_person),
        maxSessions: data.max_sessions, maxSessionsPerPerson: data.max_sessions_per_person, maxNewRequestersPerDay: data.max_new_requesters_per_day,
      },
    }));
  });

  app.get("/self", async (c) => {
    const self = await admin.self(now());
    return c.json({ config: self.config ? { day: limitOut(self.config.day), month: limitOut(self.config.month) } : null, usage: usageOut(self.usage) });
  });
  app.put("/self", async (c) => {
    const body = await parseBody(c, SelfBody);
    if (!body.ok) return body.response;
    return writeResponse(c, await admin.putSelf({ nowMs: now(), reason: body.data.reason, config: { day: limitIn(body.data.day), month: limitIn(body.data.month) } }));
  });

  app.get("/people", async (c) => {
    const page = pageOf(c);
    const { rows, total } = await admin.people({ nowMs: now(), companyId: c.req.query("company_id")?.trim() || null, ...page });
    return c.json({ people: rows.map(personOut), total, ...page });
  });
  // 本人から残りを聞かれた持ち主が、 その人の行を探す (§7.2・D7)。 ID は本文でだけ受け (URL に載せない)、 HMAC にして引くだけで
  // 保存・管理の記録・応答には出さない (CC-OKB-INV-07)。 `/people/:id/...` より前に置く。
  app.post("/people/lookup", async (c) => {
    const body = await parseBody(c, LookupBody);
    if (!body.ok) return body.response;
    const result = await admin.findPeopleByRequester({ nowMs: now(), platform: body.data.platform, requesterId: body.data.requester_id });
    c.header("Cache-Control", "no-store");
    return writeResponse(c, result, (found) => ({ people: found.people.map(personOut), missing_versions: found.missingVersions }));
  });
  // 行をまとめる (`/people/:id/...` より前に置く)。
  app.post("/people/merge", async (c) => {
    const body = await parseBody(c, MergeBody);
    if (!body.ok) return body.response;
    return writeResponse(c, await admin.merge({ nowMs: now(), ...body.data }));
  });
  app.get("/people/:id/links", async (c) => {
    const links = await admin.personLinks(c.req.param("id"));
    if (!links) return c.json({ error: "person_not_found" }, 404);
    return c.json({ links: links.map((link) => ({ id: link.id, platform: link.platform, key_version: link.keyVersion, created_at: link.createdAt })) });
  });
  app.put("/people/:id/limits", async (c) => {
    const body = await parseBody(c, PersonLimitsBody);
    if (!body.ok) return body.response;
    const { override, verified, display_name, reason } = body.data;
    const patchOverride = override === undefined ? undefined : override === null ? null : {
      ...(override.day ? { day: limitIn(override.day) } : {}),
      ...(override.month ? { month: limitIn(override.month) } : {}),
      ...(override.session ? { session: limitIn(override.session) } : {}),
    };
    return writeResponse(c, await admin.putPersonLimits({
      nowMs: now(), personId: c.req.param("id"), reason,
      patch: {
        ...(patchOverride === undefined ? {} : { override: patchOverride }),
        ...(verified === undefined ? {} : { verified }),
        ...(display_name === undefined ? {} : { displayName: display_name }),
      },
    }));
  });
  app.post("/people/:id/links", async (c) => {
    const body = await parseBody(c, LinkBody);
    if (!body.ok) return body.response;
    const { platform, requester_id, reason } = body.data;
    return writeResponse(c, await admin.addLink({ nowMs: now(), personId: c.req.param("id"), platform, requesterId: requester_id, reason }), (r) => ({ link_id: r.linkId }));
  });
  app.delete("/people/:id/links/:linkId", async (c) => {
    return writeResponse(c, await admin.removeLink({ nowMs: now(), personId: c.req.param("id"), linkId: c.req.param("linkId"), reason: (c.req.query("reason") ?? "").slice(0, 500) }));
  });
  app.post("/people/:id/links/:linkId/split", async (c) => {
    const body = await parseBody(c, ReasonBody);
    if (!body.ok) return body.response;
    return writeResponse(c, await admin.splitLink({ nowMs: now(), personId: c.req.param("id"), linkId: c.req.param("linkId"), reason: body.data.reason }), (r) => ({ person_id: r.personId }));
  });

  app.get("/ledger", async (c) => {
    const page = pageOf(c);
    const { rows, total } = await admin.ledger({ sinceMs: sinceOf(c), companyId: c.req.query("company_id")?.trim() || null, ...page });
    return c.json({
      entries: rows.map((row) => ({
        id: row.id, at: row.at, session_id: row.sessionId, launch_kind: row.launchKind, vendor: row.vendor, model: row.model,
        company_tier: row.companyTier, subject_tier: row.subjectTier, input_tokens: row.inputTokens, output_tokens: row.outputTokens,
        cache_read_tokens: row.cacheReadTokens, cache_write_tokens: row.cacheWriteTokens, web_search_requests: row.webSearchRequests,
        web_fetch_requests: row.webFetchRequests, usd: microUsdToUsd(row.microUsd), turns: row.turns, estimated: row.estimated, price_version: row.priceVersion,
      })),
      total, ...page,
    });
  });
  app.get("/refusals", async (c) => {
    const page = pageOf(c);
    const { rows, total } = await admin.refusals({ sinceMs: sinceOf(c), ...page });
    return c.json({
      refusals: rows.map((row) => ({
        id: row.id, reason: row.reason, stage: row.stage, tier_key: row.tierKey, company_id: row.companyId, session_id: row.sessionId,
        count: row.count, first_at: row.firstAt, last_at: row.lastAt,
      })),
      total, ...page,
    });
  });
  app.get("/log", async (c) => {
    const page = pageOf(c);
    const { rows, total } = await admin.adminLog(page);
    return c.json({ entries: rows, total, ...page });
  });

  app.get("/stop", async (c) => {
    const stop = await admin.stop();
    return c.json({ stopped: stop.stopped, reason: stop.reason, updated_at: stop.updatedAt });
  });
  app.put("/stop", async (c) => {
    const body = await parseBody(c, StopBody);
    if (!body.ok) return body.response;
    return writeResponse(c, await admin.putStop({ nowMs: now(), ...body.data }));
  });

  app.get("/hmac-keys", async (c) => {
    const keys = await admin.hmacKeys();
    return c.json({
      keys: keys.keys.map((key) => ({ version: key.version, state: key.state, loaded: key.loaded, link_count: key.linkCount })),
      write_version: keys.writeVersion,
      missing_versions: keys.missingVersions,
    });
  });
  app.post("/hmac-keys", async (c) => {
    const body = await parseBody(c, KeyBody);
    if (!body.ok) return body.response;
    return writeResponse(c, await admin.setHmacKeyState({ nowMs: now(), ...body.data }));
  });

  return app;
}
