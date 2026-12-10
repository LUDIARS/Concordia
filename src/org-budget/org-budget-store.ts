/**
 * 組織キー予算の保存の口 (port)。 予約・精算・期限切れ・照合・依頼者の同定を、 それぞれ 1 つのトランザクションで行う。
 *
 * 実装は非同期の DB の口 (spec/design/db-port.md) の上の port-org-budget-store.ts。 予約・精算は口の書き込みの
 * トランザクション (SQLite は `BEGIN IMMEDIATE`) で書き手を 1 本にする。 Postgres へ移るとき (B12 の後半、 移行設計の C-7) は、
 * 同じトランザクションの頭で関わる段のロックを決まった順番で取る (spec §6.3 の「Postgres での排他」)。
 *
 * 呼び出し側 (相談 API・Cc 自身のワンショット・管理の API) はこの口だけを使い、 表を直接読み書きしない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1〜§6.3・§10
 */
import type { BudgetAmount } from "./budget-amount.js";
import type { TierUsage } from "./budget-admission.js";
import type { LimitResolution, PersonBudgetConfig } from "./budget-limits.js";
import type { OrgBudgetRefusalReason } from "./budget-refusal.js";
import type { OrgKeyCallUsage } from "./budget-settlement.js";
import type { BudgetSubject, OrgBudgetLaunchKind, OrgBudgetVendor } from "./budget-tier.js";
import type { RequesterPlatform } from "./requester-hmac.js";
import type { UsageCell } from "./budget-usage-cells.js";

/** 依頼者の印 (台帳・予約・止めた記録に書くもの)。 */
export interface RequesterMark {
  hmac: string;
  keyVersion: number;
}

export type RequesterResolution =
  | { ok: true; person: PersonBudgetConfig; requester: RequesterMark; created: boolean }
  | { ok: false; reason: Extract<OrgBudgetRefusalReason, "new_requester_cap" | "requester_key_unavailable"> };

export interface ReserveInput {
  nowMs: number;
  launchKind: OrgBudgetLaunchKind;
  vendor: OrgBudgetVendor;
  model: string;
  subject: BudgetSubject;
  /** 相談のセッション (人の枠ではセッションの上限を数える)。 Cc 自身のワンショットは null。 */
  sessionId: string | null;
  /** estimateCallMaxCost の結果。 null は見積もれない (通さない)。 */
  estimate: BudgetAmount | null;
  requester: RequesterMark | null;
  /** 省けば初期値 (30 分)。 */
  ttlMs?: number;
}

export type ReserveResult =
  | { ok: true; reservationId: string; expiresAtMs: number }
  | { ok: false; reason: OrgBudgetRefusalReason; tierKey: string | null };

export interface SettleInput {
  reservationId: string;
  nowMs: number;
  /** 応答のモデル (fallback で変わりうる)。 */
  model: string;
  /** 応答の usage。 得られなければ null (見積もり額で estimated)。 */
  usage: OrgKeyCallUsage | null;
}

export type SettleResult =
  | { ok: true; ledgerId: string; microUsd: number; estimated: boolean }
  | { ok: false; reason: "not_found" };

export interface ExpireResult {
  /** 見積もり額のまま台帳へ移した予約の数。 */
  expired: number;
}

export interface ReconcileResult {
  /** 照合した升目の数。 */
  checked: number;
  /** 台帳と予約から作り直した値に直した升目。 */
  corrected: UsageCell[];
}

export interface RefusalInput {
  nowMs: number;
  reason: OrgBudgetRefusalReason;
  stage: "launch" | "call";
  tierKey: string | null;
  companyId: string | null;
  requesterHmac: string | null;
  sessionId: string | null;
}

/** 起動前の判定に使う、 会社の同時セッション数の上限 (組織キーのセッションだけを数える)。 */
export interface LaunchLimits {
  maxSessionsPerPerson: number;
  /** null は上限なし。 */
  maxSessions: number | null;
}

export interface UsageSnapshot {
  stopped: boolean;
  resolution: LimitResolution;
  tiers: TierUsage[];
}

export interface OrgBudgetStore {
  /** 受付が確かめた ID から依頼者の行を引く。 無ければ、 その会社の今日の新しい依頼者が上限未満のときだけ作る。 */
  resolveRequester(input: { nowMs: number; platform: RequesterPlatform; requesterId: string; companyId: string }): Promise<RequesterResolution>;
  /** 起動前の判定に使う、 各段の今日・今月 (とセッション) の「精算済み + 予約中」。 */
  usageSnapshot(input: { nowMs: number; vendor: OrgBudgetVendor; subject: BudgetSubject; sessionId: string | null }): Promise<UsageSnapshot>;
  /** その会社で今日作った新しい依頼者の数と上限。 */
  newRequesterCount(input: { nowMs: number; companyId: string }): Promise<{ createdToday: number; cap: number }>;
  /** 予約 (全部の段を確かめ、 通れば予約の行と集計を書く)。 通らなければ止めた記録を書く。 */
  reserve(input: ReserveInput): Promise<ReserveResult>;
  /** 精算 (台帳に 1 行、 予約を消し、 集計を予約から精算済みへ移す)。 */
  settle(input: SettleInput): Promise<SettleResult>;
  /** 期限を過ぎた予約を見積もり額のまま `estimated` で台帳へ移す。 */
  expireReservations(nowMs: number): Promise<ExpireResult>;
  /** 集計を台帳と予約から作り直して照合する (夜)。 sinceMs の日・月から後の升目を見る。 */
  reconcileUsage(input: { nowMs: number; sinceMs: number }): Promise<ReconcileResult>;
  /** 止めた記録 (同じ依頼者・同じ理由・同じ段階は 1 時間に 1 行にまとめて数える)。 */
  recordRefusal(input: RefusalInput): Promise<void>;
  isStopped(): Promise<boolean>;
  /** 起動前の判定に使う、 その会社の同時セッション数の上限。 */
  launchLimits(companyId: string): Promise<LaunchLimits>;
  setStopped(input: { nowMs: number; stopped: boolean; reason: string }): Promise<void>;
}
