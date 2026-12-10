/**
 * 相談 API の組織キー予算の入口 (application)。 起動前の判定 (§6.1) と、 ターンごとの予算の口 (meter) を作る。
 *
 * - 起動前: 停止スイッチ → 止めた依頼者 → 依頼者の行 (無ければ新しい依頼者の数が上限未満のときだけ作る) → 単価 →
 *   必須の上限・各段の今日と今月・人と会社の同時セッション数 (decideLaunch)。 断ったら止めた記録を残す。 予約はしない。
 * - ターンごと: セッションの依頼者 (受付の控えで確かめた ID) から依頼者の行を引き直し、 その人の枠で予約する meter を作る。
 *   事業者へ送る仮名の ID は依頼者の HMAC から別の鍵で作る (§6.5)。
 * - 予算の口が無い (起動の組み立てで作れなかった) ときは受けない (fail-closed)。
 * - 人の日・月の上限で断った依頼者は、 KVS の印 (使うときだけ) で次から DB を読む前に断る (§6.3 の KVS の行)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1・§6.2・§6.3・§6.5
 */
import { decideLaunch } from "../../org-budget/budget-admission.js";
import type { OrgBudgetRefusalReason } from "../../org-budget/budget-refusal.js";
import { companyIdOf, type OrgBudgetVendor } from "../../org-budget/budget-tier.js";
import type { OrgBudgetStore, RequesterMark } from "../../org-budget/org-budget-store.js";
import type { RequesterPlatform } from "../../org-budget/requester-hmac.js";
import type { VendorUserIdKey } from "../../org-budget/vendor-user-id.js";
import { isConsultLimitMarkReason, type ConsultLimitMarkStore } from "../../kvs/consult-limit-marks.js";
import type { Awaitable } from "../../shared/awaitable.js";
import { consultCallPrice } from "./consult-api-call-estimate.js";
import { OrgBudgetConsultMeter } from "./consult-api-meter.js";

/** 組織キーで動くセッションの数 (OrgBudgetSessionsRepo)。 */
export interface OrgKeySessionCounts {
  activeForPerson(personId: string): Awaitable<number>;
  activeForCompany(companyId: string): Awaitable<number>;
}

export interface ConsultBudgetDeps {
  store: OrgBudgetStore;
  sessions: OrgKeySessionCounts;
  /** 事業者へ送る仮名の ID の鍵。 無ければ送らない。 */
  vendorUserIds: VendorUserIdKey | null;
  log: { warn(message: string): void };
  nowMs?: () => number;
  /** 呼び出しを精算した後に呼ぶ (しきい値の見回り。 例外を投げない口)。 */
  onSettled?: () => void;
  /**
   * 人の日・月の上限に達した依頼者の印 (KVS、 F5a。 src/kvs/consult-limit-marks.ts)。 印があれば DB を読む前に断る。
   * 印で通す判断はしない。 無ければ (KVS を使わない) 毎回 DB で判定する。
   */
  limitMarks?: ConsultLimitMarkStore | null;
}

/** セッションの metadata に残す予算の印 (Cc だけが書く。 同時セッション数を数えるのに使う)。 */
export interface ConsultOrgBudgetMark {
  person_id: string;
  company_id: string;
}

export type ConsultLaunchAdmission =
  | { ok: true; mark: ConsultOrgBudgetMark }
  | { ok: false; reason: OrgBudgetRefusalReason };

export interface ConsultTurnBudgetOpen {
  meter: OrgBudgetConsultMeter;
  endUserId: string | null;
}

export class ConsultBudget {
  private readonly nowMs: () => number;

  constructor(private readonly deps: ConsultBudgetDeps) {
    this.nowMs = deps.nowMs ?? Date.now;
  }

  private async refuse(input: { reason: OrgBudgetRefusalReason; stage: "launch" | "call"; tierKey?: string | null; companyId: string; requester: RequesterMark | null; sessionId: string | null }): Promise<{ ok: false; reason: OrgBudgetRefusalReason }> {
    await this.deps.store.recordRefusal({
      nowMs: this.nowMs(), reason: input.reason, stage: input.stage, tierKey: input.tierKey ?? null, companyId: input.companyId,
      requesterHmac: input.requester?.hmac ?? null, sessionId: input.sessionId,
    });
    return { ok: false, reason: input.reason };
  }

  /** 起動前の判定 (§6.1)。 */
  async admitLaunch(input: {
    platform: RequesterPlatform;
    requesterId: string;
    subsidiaryId: string | null;
    vendor: OrgBudgetVendor;
    model: string;
    /** 止めた依頼者の表に入っているか。 */
    blocked: boolean;
  }): Promise<ConsultLaunchAdmission> {
    const companyId = companyIdOf(input.subsidiaryId);
    const base = { stage: "launch" as const, companyId, sessionId: null };
    if (await this.deps.store.isStopped()) return this.refuse({ ...base, reason: "stopped", requester: null });
    if (input.blocked) return this.refuse({ ...base, reason: "blocked_requester", requester: null });
    // 今日すでに人の日・月の上限で断った依頼者は、 KVS の印で早く断る (止めた記録の依頼者の印は付けない。 印は KVS の鍵の HMAC で、
    // 予算の台帳の HMAC とは別)。
    const marked = (await this.deps.limitMarks?.markedReason(input.platform, input.requesterId)) ?? null;
    if (marked) return this.refuse({ ...base, reason: marked, requester: null });
    const resolved = await this.deps.store.resolveRequester({ nowMs: this.nowMs(), platform: input.platform, requesterId: input.requesterId, companyId });
    // 依頼者の鍵が無い・新しい依頼者の数は、 保存の口が止めた記録を残している。
    if (!resolved.ok) return { ok: false, reason: resolved.reason };
    const requester = resolved.requester;
    if (!consultCallPrice(input.vendor, input.model)) return this.refuse({ ...base, reason: "uncountable", requester });
    const personId = resolved.person.personId;
    const snapshot = await this.deps.store.usageSnapshot({
      nowMs: this.nowMs(), vendor: input.vendor, subject: { kind: "person", personId, companyId }, sessionId: null,
    });
    const limits = await this.deps.store.launchLimits(companyId);
    const personActive = await this.deps.sessions.activeForPerson(personId);
    const companyActive = await this.deps.sessions.activeForCompany(companyId);
    const verdict = decideLaunch({
      stopped: snapshot.stopped,
      blockedRequester: false,
      newRequester: null,
      resolution: snapshot.resolution,
      tiers: snapshot.tiers,
      personSessions: { active: personActive, cap: limits.maxSessionsPerPerson },
      companySessions: { active: companyActive, cap: limits.maxSessions },
    });
    if (!verdict.ok) {
      if (isConsultLimitMarkReason(verdict.reason)) await this.deps.limitMarks?.mark(verdict.reason, input.platform, input.requesterId);
      return this.refuse({ ...base, reason: verdict.reason, tierKey: verdict.tierKey, requester });
    }
    return { ok: true, mark: { person_id: personId, company_id: companyId } };
  }

  /** ターンの予算の口を作る。 依頼者を引けなければ理由を返す。 */
  async openTurn(input: {
    sessionId: string;
    platform: RequesterPlatform;
    requesterId: string;
    subsidiaryId: string | null;
    vendor: OrgBudgetVendor;
    model: string;
    blocked: boolean;
  }): Promise<{ ok: true; turn: ConsultTurnBudgetOpen } | { ok: false; reason: OrgBudgetRefusalReason }> {
    const companyId = companyIdOf(input.subsidiaryId);
    if (input.blocked) return this.refuse({ reason: "blocked_requester", stage: "call", companyId, requester: null, sessionId: input.sessionId });
    const resolved = await this.deps.store.resolveRequester({ nowMs: this.nowMs(), platform: input.platform, requesterId: input.requesterId, companyId });
    if (!resolved.ok) return { ok: false, reason: resolved.reason };
    const meter = new OrgBudgetConsultMeter({
      store: this.deps.store,
      vendor: input.vendor,
      model: input.model,
      price: consultCallPrice(input.vendor, input.model),
      subject: { kind: "person", personId: resolved.person.personId, companyId },
      sessionId: input.sessionId,
      requester: resolved.requester,
      log: this.deps.log,
      nowMs: this.nowMs,
      ...(this.deps.onSettled ? { onSettled: this.deps.onSettled } : {}),
    });
    return { ok: true, turn: { meter, endUserId: this.deps.vendorUserIds?.forRequester(resolved.requester.hmac) ?? null } };
  }
}
