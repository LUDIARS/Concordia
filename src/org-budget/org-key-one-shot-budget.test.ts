import Database from "better-sqlite3";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { registerCleanup } from "../../tests/helpers/cleanup.js";
import { makeTestDb, makeTestDir, testDbPort } from "../../tests/helpers/db.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";
import { applyMigrations } from "../db/schema.js";
import { OrgBudgetConfigRepo } from "../db/org-budget-config-repo.js";
import { budgetLimit, NO_LIMIT } from "./budget-amount.js";
import { emptyOrgKeyCallUsage } from "./budget-settlement.js";
import { HEAD_OFFICE_COMPANY_ID } from "./budget-tier.js";
import type { OneShotCaller } from "./one-shot-caller.js";
import { isOrgKeyBudgetRefused, OrgKeyOneShotBudget, type OneShotBeginInput } from "./org-key-one-shot-budget.js";
import { PortOrgBudgetStore } from "./port-org-budget-store.js";

const NOW = Date.parse("2026-12-09T03:00:00Z");
const CALLER: OneShotCaller = { kind: "cc-self", purpose: "rules" };

function begin(overrides: Partial<OneShotBeginInput> = {}): OneShotBeginInput {
  return { caller: CALLER, vendor: "anthropic", model: "claude-sonnet-5", estimate: { microUsd: 200_000, turns: 1 }, timeoutMs: 120_000, ...overrides };
}

async function setup(options: { db?: Database.Database; orgMonthUsd?: number | null } = {}) {
  const db = options.db ?? makeTestDb();
  const config = new OrgBudgetConfigRepo(testDbPort(db));
  if (options.orgMonthUsd !== null) await config.putOrg(orgConfig({ month: budgetLimit(options.orgMonthUsd ?? 100, null) }), NOW);
  let thresholdChecks = 0;
  const warnings: string[] = [];
  const budget = new OrgKeyOneShotBudget({
    store: new PortOrgBudgetStore({ db: testDbPort(db), keyring: null }),
    checkThresholds: async () => { thresholdChecks += 1; return 0; },
    nowMs: () => NOW,
    log: { warn: (message) => warnings.push(message) },
  });
  return { db, config, budget, warnings, thresholdChecks: () => thresholdChecks };
}

function rows(db: Database.Database, table: string): Array<Record<string, unknown>> {
  return db.prepare(`SELECT * FROM ${table}`).all() as Array<Record<string, unknown>>;
}

function usage(db: Database.Database, tierKey: string): Record<string, unknown> | undefined {
  return db.prepare(`SELECT settled_micro_usd AS sm, settled_turns AS st, reserved_micro_usd AS rm FROM org_budget_usage
    WHERE tier_key = ? AND period_kind = 'month'`).get(tierKey) as Record<string, unknown> | undefined;
}

describe("OrgKeyOneShotBudget (Cc 自身のワンショット、 F18 B5)", () => {
  it("Cc 自身の枠・本社・組織の段に予約し、 実額で精算して台帳に 1 行。 精算の後にしきい値を見回る", async () => {
    const { db, budget, thresholdChecks } = await setup();
    const begun = await budget.begin(begin());
    expect(begun.ok).toBe(true);
    if (!begun.ok) return;
    const [reservation] = rows(db, "org_budget_reservations");
    expect(reservation).toMatchObject({
      launch_kind: "self", session_id: null, requester_hmac: null, org_tier: "org:anthropic", company_tier: `company:${HEAD_OFFICE_COMPANY_ID}`, subject_tier: "self",
      micro_usd: 200_000, turns: 1,
    });
    // 予約の期限は CLI の時間切れより長い (初期値 30 分を下回らない)。
    expect(reservation!.expires_at).toBe(NOW + 30 * 60_000);
    for (const tier of ["org:anthropic", "company:hq", "self"]) expect(usage(db, tier)).toMatchObject({ sm: 0, rm: 200_000 });

    await begun.ticket.settle({ model: "claude-sonnet-5", usage: { ...emptyOrgKeyCallUsage(), inputTokens: 1000, outputTokens: 100 } });
    expect(rows(db, "org_budget_reservations")).toEqual([]);
    const [ledger] = rows(db, "org_budget_ledger");
    // sonnet-5: 1000 × 3 + 100 × 15 micro-USD。
    expect(ledger).toMatchObject({ launch_kind: "self", subject_tier: "self", requester_hmac: null, micro_usd: 4_500, estimated: 0, input_tokens: 1000 });
    for (const tier of ["org:anthropic", "company:hq", "self"]) expect(usage(db, tier)).toMatchObject({ sm: 4_500, st: 1, rm: 0 });
    expect(thresholdChecks()).toBe(1);
    // 2 回目の精算は何もしない。
    await begun.ticket.settle({ model: "claude-sonnet-5", usage: null });
    expect(rows(db, "org_budget_ledger")).toHaveLength(1);
    expect(thresholdChecks()).toBe(1);
  });

  it("usage が分からなければ見積もり額のまま estimated で確定する (少なく見積もらない)", async () => {
    const { db, budget } = await setup();
    const begun = await budget.begin(begin());
    if (!begun.ok) throw new Error("not reserved");
    await begun.ticket.settle({ model: "claude-sonnet-5", usage: null });
    expect(rows(db, "org_budget_ledger")[0]).toMatchObject({ micro_usd: 200_000, estimated: 1 });
  });

  it("組織の段の上限が無ければ断る (既定値を持たない、 fail-closed)。 止めた記録を残し、 予約しない", async () => {
    const { db, budget } = await setup({ orgMonthUsd: null });
    const begun = await budget.begin(begin());
    expect(begun).toMatchObject({ ok: false, reason: "required_limit_missing" });
    if (!begun.ok) expect(isOrgKeyBudgetRefused(begun.message)).toBe(true);
    expect(rows(db, "org_budget_reservations")).toEqual([]);
    expect(rows(db, "org_budget_refusals")).toEqual([expect.objectContaining({ reason: "required_limit_missing", stage: "call", company_id: "hq", requester_hmac: "" })]);
  });

  it("停止スイッチが入っていれば次の予約から断る", async () => {
    const { db, budget } = await setup();
    await new PortOrgBudgetStore({ db: testDbPort(db), keyring: null }).setStopped({ nowMs: NOW, stopped: true, reason: "test" });
    expect(await budget.begin(begin())).toMatchObject({ ok: false, reason: "stopped" });
  });

  it("Cc 自身の枠・本社の段の上限を超える予約は断る", async () => {
    const self = await setup();
    await self.config.putSelf({ day: NO_LIMIT, month: budgetLimit(0.1, null) }, NOW);
    expect(await self.budget.begin(begin())).toMatchObject({ ok: false, reason: "self_tier" });
    const hq = await setup();
    await hq.config.putCompany(companyConfig(HEAD_OFFICE_COMPANY_ID, { month: budgetLimit(0.1, null) }), NOW);
    expect(await hq.budget.begin(begin())).toMatchObject({ ok: false, reason: "company_tier" });
  });

  it("見積もれない呼び出し (null) は断る", async () => {
    const { budget } = await setup();
    expect(await budget.begin(begin({ estimate: null }))).toMatchObject({ ok: false, reason: "uncountable" });
  });

  it("依頼者・セッションを持ち込む呼び出し元は予算に触れずに断る (CC-OKB-INV-11)", async () => {
    const { db, budget, warnings } = await setup();
    const caller = { ...CALLER, requester: "123456789012345678", sessionId: "s1" } as unknown as OneShotCaller;
    expect(await budget.begin(begin({ caller }))).toMatchObject({ ok: false, reason: "not_self_inference" });
    expect(rows(db, "org_budget_reservations")).toEqual([]);
    expect(rows(db, "org_budget_refusals")).toEqual([]);
    expect(warnings.join("\n")).not.toContain("123456789012345678");
  });

  it("保存の口が失敗したら呼ばない。 精算の失敗は投げない", async () => {
    const failing = new OrgKeyOneShotBudget({
      store: { reserve: async () => { throw new Error("db locked"); }, settle: async () => { throw new Error("db locked"); } },
      nowMs: () => NOW,
    });
    expect(await failing.begin(begin())).toMatchObject({ ok: false, reason: "budget_unavailable" });
    const settleFails = new OrgKeyOneShotBudget({
      store: { reserve: async () => ({ ok: true, reservationId: "r1", expiresAtMs: NOW }), settle: async () => { throw new Error("db locked"); } },
      nowMs: () => NOW,
    });
    const begun = await settleFails.begin(begin());
    if (!begun.ok) throw new Error("not reserved");
    await expect(begun.ticket.settle({ model: "claude-sonnet-5", usage: null })).resolves.toBeUndefined();
  });

  it("本体と worker が同じ DB に別の接続で予約しても、 組織の段を超えない (口の書き込みのトランザクション = BEGIN IMMEDIATE)", async () => {
    const path = join(makeTestDir("cc-okb-b5-"), "budget.db");
    const open = () => {
      const db = new Database(path);
      db.pragma("journal_mode = WAL");
      db.pragma("busy_timeout = 5000");
      registerCleanup(() => db.close());
      return db;
    };
    const first = open();
    applyMigrations(first);
    // 組織の月の上限 0.3 USD: 0.2 USD の予約は 1 本だけ通る。
    const main = await setup({ db: first, orgMonthUsd: 0.3 });
    const worker = new OrgKeyOneShotBudget({ store: new PortOrgBudgetStore({ db: testDbPort(open()), keyring: null }), nowMs: () => NOW });
    const results = await Promise.all([main.budget.begin(begin()), worker.begin(begin())]);
    expect(results.filter((result) => result.ok)).toHaveLength(1);
    expect(results.find((result) => !result.ok)).toMatchObject({ reason: "org_tier" });
    expect(rows(first, "org_budget_reservations")).toHaveLength(1);
  });
});
