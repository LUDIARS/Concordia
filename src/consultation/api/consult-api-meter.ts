/**
 * 相談 API の 1 ターン分の組織キー予算の口 (application)。 API を呼ぶたびに最大の費用で予約し、 応答のあとで精算する。
 *
 * - 見積もり: 要求本文の入力の上限 (文脈の上限で抑える)・`max_tokens`・道具の回数から estimateCallMaxCost で出す。
 *   単価は consultCallPrice (fallback を含めて高い方)。 単価が無い・道具の回数に上限が無い呼び出しは見積もれないので、
 *   見積もり無し (null) で予約に回し、 保存の口が止めた記録を残して断る (呼ばない)。
 * - ターンの最初の呼び出し (`reducible`) だけ、 予算に収まらなければ道具の回数を減らした段で予約する。 段は今の使用量
 *   (usageSnapshot) と判定の純関数で選び、 予約そのものは保存の口が 1 つのトランザクションで確かめ直す。
 * - 回数はターンの最初の予約で 1 回分取る (§6.2)。
 * - 精算: 応答の usage (この 1 回の分) で精算する。 usage が無ければ見積もり額のまま `estimated`。 実額が予約を上回ったら
 *   見積もりの見直しのため警告をログに出す (金額は出すが、 依頼者の ID・本文は出さない)。
 * - ターンの終わりに精算していない予約が残っていれば、 usage 無しで精算する (closeOutstanding)。
 * - 情報保護の判定で止めた発言も 1 回分として数える (F5b、 countBlockedTurn)。 費用は 0。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2
 */
import type { OrgKeyPrice } from "../../cost/price-table.js";
import type { BudgetAmount } from "../../org-budget/budget-amount.js";
import { decideReservation } from "../../org-budget/budget-admission.js";
import { estimateCallMaxCost } from "../../org-budget/budget-estimate.js";
import type { OrgBudgetRefusalReason } from "../../org-budget/budget-refusal.js";
import { emptyOrgKeyCallUsage, type OrgKeyCallUsage } from "../../org-budget/budget-settlement.js";
import type { BudgetSubject, OrgBudgetVendor } from "../../org-budget/budget-tier.js";
import type { OrgBudgetStore, RequesterMark } from "../../org-budget/org-budget-store.js";
import { allowanceLadder, type ToolAllowance } from "./consult-api-call-estimate.js";
import { requestInputTokensUpperBound } from "./consult-api-estimate.js";
import type { ConsultCallMeter, ConsultCallPlan, ConsultCallReservation, ConsultUsage } from "./consult-api-types.js";

export interface ConsultMeterDeps {
  store: OrgBudgetStore;
  vendor: OrgBudgetVendor;
  /** 呼ぶモデル (予約の行に残す)。 */
  model: string;
  /** 見積もりの単価 (consultCallPrice)。 null は単価が無い (呼ばない)。 */
  price: OrgKeyPrice | null;
  subject: Extract<BudgetSubject, { kind: "person" }>;
  sessionId: string;
  requester: RequesterMark;
  log: { warn(message: string): void };
  nowMs?: () => number;
  /** 精算できた後に呼ぶ (しきい値の見回り)。 例外を投げない口を渡す。 */
  onSettled?: () => void;
}

/** 応答の usage を精算の形にする (純関数)。 1 時間の書き込みの内訳が無ければ 5 分として数える。 */
export function orgKeyCallUsageOf(usage: ConsultUsage): OrgKeyCallUsage {
  const cacheWrite1h = Math.min(usage.cacheWrite1hTokens, usage.cacheWriteTokens);
  return {
    inputTokens: usage.inputTokens,
    cacheReadTokens: usage.cacheReadTokens,
    cacheWrite5mTokens: usage.cacheWriteTokens - cacheWrite1h,
    cacheWrite1hTokens: cacheWrite1h,
    outputTokens: usage.outputTokens,
    webSearchRequests: usage.webSearchRequests,
    webFetchRequests: usage.webFetchRequests,
  };
}

export class OrgBudgetConsultMeter implements ConsultCallMeter {
  private turnCounted = false;
  private readonly outstanding = new Map<string, BudgetAmount>();
  private readonly nowMs: () => number;

  constructor(private readonly deps: ConsultMeterDeps) {
    this.nowMs = deps.nowMs ?? Date.now;
  }

  private estimate(plan: ConsultCallPlan, inputTokens: number, allowance: ToolAllowance): BudgetAmount | null {
    if (plan.unbounded) return null;
    return estimateCallMaxCost({
      price: this.deps.price,
      inputTokens,
      maxOutputTokens: plan.maxOutputTokens,
      webSearchUses: allowance.webSearch,
      webFetch: plan.webFetch && allowance.webFetch > 0 ? { uses: allowance.webFetch, maxContentTokens: plan.webFetch.maxContentTokens } : null,
      countsTurn: !this.turnCounted,
    });
  }

  /** 予算に収まる最初の段を選ぶ。 どれも収まらなければ最後の段 (予約で断られ、 止めた記録が残る)。 */
  private async chooseStep(plan: ConsultCallPlan, inputTokens: number): Promise<{ allowance: ToolAllowance; estimate: BudgetAmount | null }> {
    const full = { webSearch: plan.webSearchUses, webFetch: plan.webFetch?.uses ?? 0 };
    const steps = plan.reducible ? allowanceLadder(full) : [full];
    if (steps.length === 1) return { allowance: full, estimate: this.estimate(plan, inputTokens, full) };
    const snapshot = await this.deps.store.usageSnapshot({ nowMs: this.nowMs(), vendor: this.deps.vendor, subject: this.deps.subject, sessionId: this.deps.sessionId });
    let last: { allowance: ToolAllowance; estimate: BudgetAmount | null } = { allowance: full, estimate: null };
    for (const allowance of steps) {
      const estimate = this.estimate(plan, inputTokens, allowance);
      last = { allowance, estimate };
      if (decideReservation({ stopped: snapshot.stopped, resolution: snapshot.resolution, tiers: snapshot.tiers, request: estimate }).ok) return last;
    }
    return last;
  }

  async reserve(plan: ConsultCallPlan): Promise<ConsultCallReservation> {
    const inputTokens = requestInputTokensUpperBound(plan.parts);
    const { allowance, estimate } = await this.chooseStep(plan, inputTokens);
    const result = await this.deps.store.reserve({
      nowMs: this.nowMs(),
      launchKind: "consult",
      vendor: this.deps.vendor,
      model: this.deps.model,
      subject: this.deps.subject,
      sessionId: this.deps.sessionId,
      estimate,
      requester: this.deps.requester,
    });
    if (!result.ok) return { ok: false, reason: result.reason };
    this.turnCounted = true;
    this.outstanding.set(result.reservationId, estimate!);
    return { ok: true, ticket: result.reservationId, webSearchUses: allowance.webSearch, webFetchUses: allowance.webFetch };
  }

  async settle(ticket: string, result: { usage: ConsultUsage | null; model: string }): Promise<void> {
    const reserved = this.outstanding.get(ticket);
    if (!reserved) return;
    this.outstanding.delete(ticket);
    const settled = await this.deps.store.settle({
      reservationId: ticket,
      nowMs: this.nowMs(),
      model: result.model,
      usage: result.usage ? orgKeyCallUsageOf(result.usage) : null,
    });
    if (!settled.ok) {
      this.deps.log.warn(`consult-api settle failed session=${this.deps.sessionId} reason=${settled.reason}`);
      return;
    }
    this.deps.onSettled?.();
    if (!settled.estimated && settled.microUsd > reserved.microUsd) {
      this.deps.log.warn(
        `consult-api actual cost exceeded the reservation session=${this.deps.sessionId} model=${result.model} actual_micro_usd=${settled.microUsd} reserved_micro_usd=${reserved.microUsd}`,
      );
    }
  }

  /** 精算していない予約を usage 無し (見積もり額のまま) で精算する。 ターンの終わりに呼ぶ。 */
  async closeOutstanding(): Promise<void> {
    for (const ticket of [...this.outstanding.keys()]) {
      await this.settle(ticket, { usage: null, model: this.deps.model });
    }
  }

  /** 情報保護の判定で止めた発言を 1 回分として数える (F5b)。 回数が尽きていれば理由を返す。 */
  async countBlockedTurn(): Promise<{ ok: true } | { ok: false; reason: OrgBudgetRefusalReason }> {
    const result = await this.deps.store.reserve({
      nowMs: this.nowMs(),
      launchKind: "consult",
      vendor: this.deps.vendor,
      model: this.deps.model,
      subject: this.deps.subject,
      sessionId: this.deps.sessionId,
      estimate: { microUsd: 0, turns: 1 },
      requester: this.deps.requester,
    });
    if (!result.ok) return { ok: false, reason: result.reason };
    await this.deps.store.settle({ reservationId: result.reservationId, nowMs: this.nowMs(), model: this.deps.model, usage: emptyOrgKeyCallUsage() });
    return { ok: true };
  }
}
