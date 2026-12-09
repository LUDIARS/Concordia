/**
 * Cc 自身のワンショットを組織キー予算に通す口 (application service)。
 *
 * - 呼ぶ前に最大の費用を「Cc 自身」の枠 (と本社・組織の段) に予約する。 予約は保存の口 (OrgBudgetStore.reserve) が
 *   `BEGIN IMMEDIATE` の 1 トランザクションで行い、 停止スイッチ・必須の上限 (既定値を持たない)・各段の日と月を確かめる。
 *   通らなければ呼ばない (止めた記録は保存の口が書く)。
 * - 呼び出し元は Cc 自身の推論だけ (checkSelfInferenceCaller)。 依頼者・人の段・セッションを持ち込めない (CC-OKB-INV-11)。
 * - 終わったら実額で精算する (台帳に 1 行、 予約を消す。 これも 1 トランザクション)。 usage が分からなければ見積もり額のまま
 *   `estimated` で確定する。 精算の後にしきい値の見回り (checkThresholds) を呼ぶ。
 * - 精算に失敗した予約は期限まで残り、 期限を過ぎたら見積もり額のまま台帳へ移る (分からない費用を少なく見積もらない)。
 *
 * DB・env・CLI には触れない (保存の口と時計を受け取る)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2・§6.3・CC-OKB-INV-02・CC-OKB-INV-11
 * @implements spec/feature/separate-account-one-shot.md (SPEC-CC-SEPARATE-ACCOUNT-ONESHOT) §10
 */
import type { BudgetAmount } from "./budget-amount.js";
import { ORG_BUDGET_DEFAULTS } from "./budget-defaults.js";
import type { OrgBudgetRefusalReason } from "./budget-refusal.js";
import type { OrgKeyCallUsage } from "./budget-settlement.js";
import type { OrgBudgetVendor } from "./budget-tier.js";
import { checkSelfInferenceCaller, type OneShotCaller } from "./one-shot-caller.js";
import type { OrgBudgetStore } from "./org-budget-store.js";

/** 結果の stderr の先頭に付ける、 予算で止めたことの印。 */
export const ORG_KEY_BUDGET_REFUSED = "org_key_budget_refused";

/** 予約の期限に足す余裕 (CLI の時間切れの後に精算が遅れても期限で消えないように)。 */
export const ONE_SHOT_RESERVATION_MARGIN_MS = 5 * 60_000;

export type OneShotRefusalReason = OrgBudgetRefusalReason | "not_self_inference" | "budget_unavailable";

export interface OneShotBeginInput {
  caller: OneShotCaller;
  vendor: OrgBudgetVendor;
  /** 解決済みのモデル ID。 */
  model: string;
  /** 予約する最大の費用。 null は見積もれない (予約は通らない)。 */
  estimate: BudgetAmount | null;
  /** CLI の時間切れ (予約の期限を決める)。 */
  timeoutMs: number;
}

export interface OneShotSettleInput {
  /** 精算に使うモデル (応答のモデル)。 */
  model: string;
  /** 応答の usage。 分からなければ null (見積もり額のまま `estimated`)。 */
  usage: OrgKeyCallUsage | null;
}

export interface OneShotTicket {
  reservationId: string;
  /** 精算する (1 回だけ。 2 回目からは何もしない)。 失敗しても投げない (予約は期限で台帳へ移る)。 */
  settle(input: OneShotSettleInput): Promise<void>;
}

export type OneShotBegin =
  | { ok: true; ticket: OneShotTicket }
  | { ok: false; reason: OneShotRefusalReason; message: string };

/** 予算の口のうちワンショットが使うもの。 */
export type OneShotBudgetStore = Pick<OrgBudgetStore, "reserve" | "settle">;

export interface OrgKeyOneShotBudgetDeps {
  store: OneShotBudgetStore;
  /** 精算の後のしきい値の見回り (本体だけ。 worker は本体の 5 分ごとの見回りに任せる)。 */
  checkThresholds?: () => Promise<number>;
  nowMs?: () => number;
  log?: { warn(message: string): void };
}

/** ワンショットの予算の口 (adapter が差し替えられるように型を分ける)。 */
export interface OneShotBudget {
  begin(input: OneShotBeginInput): Promise<OneShotBegin>;
}

/** 止めた理由の文 (Cc の中のログ・結果の stderr に出す。 金額・上限の値は入れない)。 */
export function oneShotRefusalMessage(reason: OneShotRefusalReason): string {
  return `${ORG_KEY_BUDGET_REFUSED}: ${reason}: 組織キー予算 (Cc 自身の枠・本社・組織の段) で止めたため、AI の処理を行いませんでした。`
    + " 個人のログインでは動かしません。 管理者は WebUI の組織キー予算で上限と停止スイッチを確かめてください。";
}

/** 結果の stderr が予算で止めたことを示すか。 */
export function isOrgKeyBudgetRefused(stderr: string | null | undefined): boolean {
  return typeof stderr === "string" && stderr.startsWith(ORG_KEY_BUDGET_REFUSED);
}

function refused(reason: OneShotRefusalReason): OneShotBegin {
  return { ok: false, reason, message: oneShotRefusalMessage(reason) };
}

export class OrgKeyOneShotBudget implements OneShotBudget {
  private readonly store: OneShotBudgetStore;
  private readonly checkThresholds: (() => Promise<number>) | null;
  private readonly nowMs: () => number;
  private readonly log: { warn(message: string): void } | null;

  constructor(deps: OrgKeyOneShotBudgetDeps) {
    this.store = deps.store;
    this.checkThresholds = deps.checkThresholds ?? null;
    this.nowMs = deps.nowMs ?? (() => Date.now());
    this.log = deps.log ?? null;
  }

  async begin(input: OneShotBeginInput): Promise<OneShotBegin> {
    const caller = checkSelfInferenceCaller(input.caller);
    if (!caller.ok) {
      this.log?.warn(`org key one-shot refused: ${caller.reason} (${caller.detail})`);
      return refused(caller.reason);
    }
    const timeoutMs = Number.isFinite(input.timeoutMs) && input.timeoutMs > 0 ? input.timeoutMs : 0;
    const ttlMs = Math.max(ORG_BUDGET_DEFAULTS.reservationTtlMs, timeoutMs + ONE_SHOT_RESERVATION_MARGIN_MS);
    let reserved;
    try {
      reserved = await this.store.reserve({
        nowMs: this.nowMs(),
        launchKind: "self",
        vendor: input.vendor,
        model: input.model,
        subject: { kind: "self" },
        sessionId: null,
        estimate: input.estimate,
        requester: null,
        ttlMs,
      });
    } catch (error) {
      // 予約を確かめられなければ呼ばない (fail-closed)。
      this.log?.warn(`org key one-shot reservation failed (${caller.caller.purpose}): ${(error as Error).message}`);
      return refused("budget_unavailable");
    }
    if (!reserved.ok) {
      this.log?.warn(`org key one-shot refused by the budget (${caller.caller.purpose}): ${reserved.reason}`);
      return refused(reserved.reason);
    }
    return { ok: true, ticket: this.ticket(reserved.reservationId, caller.caller.purpose) };
  }

  private ticket(reservationId: string, purpose: string): OneShotTicket {
    let settled = false;
    return {
      reservationId,
      settle: async (input) => {
        if (settled) return;
        settled = true;
        try {
          const result = await this.store.settle({ reservationId, nowMs: this.nowMs(), model: input.model, usage: input.usage });
          if (!result.ok) this.log?.warn(`org key one-shot settlement found no reservation (${purpose})`);
        } catch (error) {
          this.log?.warn(`org key one-shot settlement failed (${purpose}): ${(error as Error).message}`);
          return;
        }
        if (!this.checkThresholds) return;
        try {
          await this.checkThresholds();
        } catch (error) {
          this.log?.warn(`org budget threshold check after a one-shot failed: ${(error as Error).message}`);
        }
      },
    };
  }
}
