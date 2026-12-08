import { describe, expect, it } from "vitest";
import { budgetLimit, NO_LIMIT, ZERO_AMOUNT, type BudgetAmount } from "./budget-amount.js";
import { decideLaunch, decideReservation, newRequesterAllowed, tierRefusalReason, type TierUsage } from "./budget-admission.js";
import { resolveSubjectLimits, type LimitResolution } from "./budget-limits.js";
import { companyConfig, orgConfig } from "../../tests/helpers/org-budget-fixtures.js";

const subject = { kind: "person", personId: "p1", companyId: "sub1" } as const;

function resolved(): Extract<LimitResolution, { ok: true }> {
  const result = resolveSubjectLimits({
    vendor: "anthropic", subject,
    org: orgConfig({ day: budgetLimit(20, null), month: budgetLimit(100, null) }),
    company: companyConfig("sub1", { day: budgetLimit(10, 100), month: budgetLimit(50, null) }),
    person: { personId: "p1", companyId: "sub1", verified: true, override: null },
    self: null,
  });
  if (!result.ok) throw new Error("fixture must resolve");
  return result;
}

function usage(resolution: Extract<LimitResolution, { ok: true }>, used: Partial<Record<"org" | "company" | "person" | "session", Partial<Record<"day" | "month", BudgetAmount>> | BudgetAmount>> = {}): TierUsage[] {
  const keys = ["org", "company", "person"] as const;
  return resolution.tiers.map((limits, index) => {
    const own = (used[keys[index]!] ?? {}) as Partial<Record<"day" | "month", BudgetAmount>>;
    return {
      limits,
      day: own.day ?? ZERO_AMOUNT,
      month: own.month ?? ZERO_AMOUNT,
      session: limits.session ? (used.session as BudgetAmount | undefined) ?? ZERO_AMOUNT : null,
    };
  });
}

const usd = (n: number): number => Math.round(n * 1_000_000);

describe("decideReservation (CC-OKB-INV-02)", () => {
  const resolution = resolved();

  it("全部の段で上限以下なら通す (ちょうどを含む)", () => {
    const tiers = usage(resolution, { person: { day: { microUsd: usd(4), turns: 10 } } });
    expect(decideReservation({ stopped: false, resolution, tiers, request: { microUsd: usd(1), turns: 1 } })).toEqual({ ok: true });
  });

  it("人の日・月・セッションの上限", () => {
    const req = { microUsd: usd(1), turns: 1 };
    expect(decideReservation({ stopped: false, resolution, tiers: usage(resolution, { person: { day: { microUsd: usd(4.5), turns: 0 } } }), request: req }))
      .toEqual({ ok: false, reason: "person_day", tierKey: "person:p1", period: "day" });
    expect(decideReservation({ stopped: false, resolution, tiers: usage(resolution, { person: { month: { microUsd: 0, turns: 300 } } }), request: req }))
      .toMatchObject({ ok: false, reason: "person_month", period: "month" });
    expect(decideReservation({ stopped: false, resolution, tiers: usage(resolution, { session: { microUsd: usd(2.5), turns: 0 } }), request: req }))
      .toMatchObject({ ok: false, reason: "session", period: "session" });
  });

  it("会社・組織の段 (組織から先に見る)", () => {
    const req = { microUsd: usd(1), turns: 0 };
    expect(decideReservation({ stopped: false, resolution, tiers: usage(resolution, { company: { day: { microUsd: usd(9.5), turns: 0 } } }), request: req }))
      .toEqual({ ok: false, reason: "company_tier", tierKey: "company:sub1", period: "day" });
    expect(decideReservation({ stopped: false, resolution, tiers: usage(resolution, { company: { day: { microUsd: 0, turns: 100 } } }), request: { microUsd: 0, turns: 1 } }))
      .toMatchObject({ ok: false, reason: "company_tier" });
    expect(decideReservation({
      stopped: false, resolution,
      tiers: usage(resolution, { org: { month: { microUsd: usd(99.5), turns: 0 } }, person: { day: { microUsd: usd(5), turns: 0 } } }),
      request: req,
    })).toEqual({ ok: false, reason: "org_tier", tierKey: "org:anthropic", period: "month" });
  });

  it("停止スイッチ・必須の欠け・見積もれない呼び出しは通さない", () => {
    const tiers = usage(resolution);
    expect(decideReservation({ stopped: true, resolution, tiers, request: ZERO_AMOUNT })).toMatchObject({ ok: false, reason: "stopped" });
    const missing: LimitResolution = { ok: false, missing: [{ kind: "org_month", vendor: "anthropic" }] };
    expect(decideReservation({ stopped: false, resolution: missing, tiers, request: ZERO_AMOUNT }))
      .toEqual({ ok: false, reason: "required_limit_missing", tierKey: null, period: null, missing: missing.missing });
    expect(decideReservation({ stopped: false, resolution, tiers, request: null })).toMatchObject({ ok: false, reason: "uncountable" });
    expect(decideReservation({ stopped: false, resolution, tiers: [], request: ZERO_AMOUNT })).toMatchObject({ ok: false, reason: "uncountable" });
  });

  it("セッションの上限があるのに使用量が無ければ通さない", () => {
    const tiers = usage(resolution).map((tier) => ({ ...tier, session: null }));
    expect(decideReservation({ stopped: false, resolution, tiers, request: ZERO_AMOUNT })).toMatchObject({ ok: false, reason: "uncountable", period: "session" });
  });

  it("Cc 自身の枠", () => {
    expect(tierRefusalReason({ kind: "self" }, "day")).toBe("self_tier");
    expect(tierRefusalReason({ kind: "person", personId: "x" }, "session")).toBe("session");
  });
});

describe("decideLaunch (起動前、 予約はしない)", () => {
  const resolution = resolved();
  const base = {
    stopped: false, blockedRequester: false, newRequester: null, resolution, tiers: usage(resolution),
    personSessions: { active: 0, cap: 2 }, companySessions: { active: 0, cap: null },
  };

  it("全部通れば起動してよい", () => {
    expect(decideLaunch(base)).toEqual({ ok: true });
  });

  it("停止スイッチ → 止めた依頼者 → 新しい依頼者の数 → 必須の上限 の順", () => {
    expect(decideLaunch({ ...base, stopped: true, blockedRequester: true })).toMatchObject({ reason: "stopped" });
    expect(decideLaunch({ ...base, blockedRequester: true, newRequester: { createdToday: 99, cap: 1 } })).toMatchObject({ reason: "blocked_requester" });
    expect(decideLaunch({ ...base, newRequester: { createdToday: 10, cap: 10 }, resolution: { ok: false, missing: [] } })).toMatchObject({ reason: "new_requester_cap" });
    expect(decideLaunch({ ...base, newRequester: { createdToday: 9, cap: 10 } })).toEqual({ ok: true });
    expect(decideLaunch({ ...base, resolution: { ok: false, missing: [{ kind: "company_month", companyId: "sub1" }] } }))
      .toMatchObject({ reason: "required_limit_missing", missing: [{ kind: "company_month", companyId: "sub1" }] });
  });

  it("今日・今月が上限に達していれば断る (上限未満なら通す)", () => {
    expect(decideLaunch({ ...base, tiers: usage(resolution, { person: { day: { microUsd: usd(5), turns: 0 } } }) })).toMatchObject({ reason: "person_day" });
    expect(decideLaunch({ ...base, tiers: usage(resolution, { person: { day: { microUsd: usd(5) - 1, turns: 49 } } }) })).toEqual({ ok: true });
    expect(decideLaunch({ ...base, tiers: usage(resolution, { org: { month: { microUsd: usd(100), turns: 0 } } }) })).toMatchObject({ reason: "org_tier" });
  });

  it("セッションの使用量は見ない (新しいセッション)", () => {
    expect(decideLaunch({ ...base, tiers: usage(resolution, { session: { microUsd: usd(100), turns: 100 } }) })).toEqual({ ok: true });
  });

  it("人と会社の同時セッション数", () => {
    expect(decideLaunch({ ...base, personSessions: { active: 2, cap: 2 } })).toMatchObject({ reason: "person_concurrency" });
    expect(decideLaunch({ ...base, companySessions: { active: 5, cap: 5 } })).toMatchObject({ reason: "company_concurrency" });
    expect(decideLaunch({ ...base, personSessions: { active: 9, cap: null }, companySessions: null })).toEqual({ ok: true });
  });

  it("上限の無い段は見ない", () => {
    const tiers = usage(resolution).map((tier) => ({ ...tier, limits: { ...tier.limits, day: NO_LIMIT } }));
    expect(decideLaunch({ ...base, tiers })).toEqual({ ok: true });
  });
});

describe("newRequesterAllowed", () => {
  it("今日の数が上限未満のときだけ", () => {
    expect(newRequesterAllowed(9, 10)).toBe(true);
    expect(newRequesterAllowed(10, 10)).toBe(false);
    expect(newRequesterAllowed(0, 0)).toBe(false);
  });
});
