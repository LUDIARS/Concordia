/**
 * 組織キー予算の可否の判定 (純関数)。 起動前の判定 (§6.1) と、 API を呼ぶたびの予約の判定 (§6.2) を持つ。
 *
 * - 予約: 組織・会社・枠のすべての段の日と月 (とセッション) で「精算済み + 予約中 + 今回の最大の見積もり」が上限以下のときだけ通す
 *   (CC-OKB-INV-02)。 停止スイッチが入っていれば通さない。 見積もれない (単価が無い) 呼び出しは通さない。
 * - 起動前: 停止スイッチ → 止めた依頼者 → 新しい依頼者の数 → 必須の上限 → 各段の今日・今月が上限未満 → 人と会社の同時数。
 *   起動前は早く断るためだけで、 予約はしない。
 * - 段は組織 → 会社 → 枠、 期間は日 → 月 → セッションの順に見て、 最初に当たったものを理由にする。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §4 (CC-OKB-INV-02・03)・§6.1・§6.2
 */
import { fitsWithin, type BudgetAmount, type BudgetLimit } from "./budget-amount.js";
import type { BudgetPeriodKind } from "./budget-period.js";
import type { LimitResolution, RequiredLimit, ResolvedTierLimits } from "./budget-limits.js";
import { budgetTierKey, type BudgetTier } from "./budget-tier.js";
import type { OrgBudgetRefusalReason } from "./budget-refusal.js";

/** 1 つの段の、 期間ごとの「精算済み + 予約中」。 */
export interface TierUsage {
  limits: ResolvedTierLimits;
  day: BudgetAmount;
  month: BudgetAmount;
  /** セッションの上限を持つ段のときだけ。 */
  session: BudgetAmount | null;
}

export type BudgetVerdict =
  | { ok: true }
  | { ok: false; reason: OrgBudgetRefusalReason; tierKey: string | null; period: BudgetPeriodKind | null; missing?: RequiredLimit[] };

/** 段と期間から断る理由を決める。 */
export function tierRefusalReason(tier: BudgetTier, period: BudgetPeriodKind): OrgBudgetRefusalReason {
  switch (tier.kind) {
    case "org": return "org_tier";
    case "company": return "company_tier";
    case "self": return "self_tier";
    case "person": return period === "day" ? "person_day" : period === "month" ? "person_month" : "session";
  }
}

/** 全部の段・期間で request を足しても上限以下か。 最初に超えたものを返す。 */
function firstExceeded(tiers: readonly TierUsage[], request: BudgetAmount): BudgetVerdict {
  for (const usage of tiers) {
    const periods: Array<[BudgetPeriodKind, BudgetAmount | null, BudgetLimit | null]> = [
      ["day", usage.day, usage.limits.day],
      ["month", usage.month, usage.limits.month],
      ["session", usage.session, usage.limits.session],
    ];
    for (const [period, used, limit] of periods) {
      if (!limit) continue;
      // セッションの上限があるのに使用量が渡されていなければ、 判定できないので通さない (fail-closed)。
      if (!used) return { ok: false, reason: "uncountable", tierKey: budgetTierKey(usage.limits.tier), period };
      if (!fitsWithin(used, request, limit)) {
        return { ok: false, reason: tierRefusalReason(usage.limits.tier, period), tierKey: budgetTierKey(usage.limits.tier), period };
      }
    }
  }
  return { ok: true };
}

/** 予約してよいか (API を呼ぶたび)。 request は estimateCallMaxCost の結果 (null は見積もれない)。 */
export function decideReservation(input: {
  stopped: boolean;
  resolution: LimitResolution;
  tiers: readonly TierUsage[];
  request: BudgetAmount | null;
}): BudgetVerdict {
  if (input.stopped) return { ok: false, reason: "stopped", tierKey: null, period: null };
  if (!input.resolution.ok) return { ok: false, reason: "required_limit_missing", tierKey: null, period: null, missing: input.resolution.missing };
  if (!input.request) return { ok: false, reason: "uncountable", tierKey: null, period: null };
  // 段の使用量が 1 つも無ければ判定できないので通さない (fail-closed)。
  if (input.tiers.length === 0) return { ok: false, reason: "uncountable", tierKey: null, period: null };
  return firstExceeded(input.tiers, input.request);
}

/** 起動前の判定で「まだ使える」とみなす最小の量 (1 回分と 1 micro-USD。 整数なので「上限未満」と同じ)。 */
const LAUNCH_PROBE: BudgetAmount = Object.freeze({ microUsd: 1, turns: 1 });

export interface ConcurrencyState {
  active: number;
  /** null は上限なし。 */
  cap: number | null;
}

/** 同時セッション数が上限に達しているか (いまの数 ≧ 上限。 上限 null は無制限)。 起動前の判定と画面の表示で共通。 */
export function concurrencyReached(state: ConcurrencyState | null): boolean {
  return state !== null && state.cap !== null && state.active >= state.cap;
}

/** 新しい依頼者を作ってよいか (その会社の今日の数が上限未満)。 */
export function newRequesterAllowed(createdToday: number, cap: number): boolean {
  return createdToday < cap;
}

/** 起動前の判定 (§6.1)。 予約はしない。 */
export function decideLaunch(input: {
  stopped: boolean;
  blockedRequester: boolean;
  /** 依頼者の行がまだ無いとき、 その会社の今日の新しい依頼者の数と上限。 行があれば null。 */
  newRequester: { createdToday: number; cap: number } | null;
  resolution: LimitResolution;
  /** 今日・今月の「精算済み + 予約中」。 新しいセッションなのでセッションの分は見ない。 */
  tiers: readonly TierUsage[];
  personSessions: ConcurrencyState | null;
  companySessions: ConcurrencyState | null;
}): BudgetVerdict {
  if (input.stopped) return { ok: false, reason: "stopped", tierKey: null, period: null };
  if (input.blockedRequester) return { ok: false, reason: "blocked_requester", tierKey: null, period: null };
  if (input.newRequester && !newRequesterAllowed(input.newRequester.createdToday, input.newRequester.cap)) {
    return { ok: false, reason: "new_requester_cap", tierKey: null, period: null };
  }
  if (!input.resolution.ok) return { ok: false, reason: "required_limit_missing", tierKey: null, period: null, missing: input.resolution.missing };
  const withoutSession = input.tiers.map((usage) => ({ ...usage, session: null, limits: { ...usage.limits, session: null } }));
  const verdict = firstExceeded(withoutSession, LAUNCH_PROBE);
  if (!verdict.ok) return verdict;
  if (concurrencyReached(input.personSessions)) {
    return { ok: false, reason: "person_concurrency", tierKey: null, period: null };
  }
  if (concurrencyReached(input.companySessions)) {
    return { ok: false, reason: "company_concurrency", tierKey: null, period: null };
  }
  return { ok: true };
}
