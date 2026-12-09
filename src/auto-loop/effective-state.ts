/**
 * オートループの実効の状態 (いま本当に巡回しているか) と、 止まっている理由 (純関数)。
 *
 * 設定 (プロジェクト・カテゴリ・スタンピードの ON/OFF) は保存できても、 巡回が始まっていなければ何も動かない。
 * 画面が保存値だけを出すと ON に見えて読み違えるので、 実効値 (OFF) と理由を一緒に返す (持ち主の判断 D9)。
 *
 * 理由は重ねて出す (どれか 1 つでもあれば OFF):
 * - `separate_account_route_missing`: 個人契約では無人の巡回を動かさない。 組織キーで巡回する経路 (F11) がまだ無い。
 * - `org_budget_*`: 組織キーで巡回するとき入る「Cc 自身」の枠・本社・組織の段で、 いま起動を始められない。
 * - `scheduler_not_running`: 上のどれにも当たらないのに巡回が動いていない (起動の前・止めた後)。
 *
 * 文は持ち主が読む管理の画面向けで、 金額・割合・残りの値を書かない。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §2・§12 (D9)
 * @implements spec/feature/auto-loop-mode.md
 */
import type { BudgetVerdict } from "../org-budget/budget-admission.js";

export type AutoLoopStopReason =
  | "separate_account_route_missing"
  | "org_budget_stopped"
  | "org_budget_required_limit_missing"
  | "org_budget_exhausted"
  | "org_budget_unavailable"
  | "scheduler_not_running";

export const AUTO_LOOP_STOP_TEXT: Readonly<Record<AutoLoopStopReason, string>> = Object.freeze({
  separate_account_route_missing:
    "個人契約では無人の巡回を動かしません。組織キーで巡回する経路ができるまで止めています。",
  org_budget_stopped: "組織キー予算の停止スイッチが入っています。",
  org_budget_required_limit_missing: "組織キー予算の必須の上限 (組織の段) が未設定です。予算の画面で入れてください。",
  org_budget_exhausted: "組織キー予算の「Cc 自身」の枠、本社、または組織の段の今日か今月の上限に達しています。",
  org_budget_unavailable: "組織キー予算を確かめられません。",
  scheduler_not_running: "巡回が動いていません。",
});

/** 予算の状態。 予算の口が無い・読めないときは unavailable。 */
export type AutoLoopBudgetState = { kind: "verdict"; verdict: BudgetVerdict } | { kind: "unavailable" };

export interface AutoLoopEffectiveState {
  /** いま巡回しているか。 */
  running: boolean;
  reasons: Array<{ code: AutoLoopStopReason; text: string }>;
}

/** 予算の判定を、 止まっている理由へ写す。 通れば null。 */
export function budgetStopReason(state: AutoLoopBudgetState): AutoLoopStopReason | null {
  if (state.kind === "unavailable") return "org_budget_unavailable";
  const verdict = state.verdict;
  if (verdict.ok) return null;
  switch (verdict.reason) {
    case "stopped": return "org_budget_stopped";
    case "required_limit_missing": return "org_budget_required_limit_missing";
    case "uncountable": return "org_budget_unavailable";
    default: return "org_budget_exhausted";
  }
}

export function autoLoopEffectiveState(input: {
  /** 巡回 (scheduler) が動いているか。 */
  schedulerRunning: boolean;
  /** 無人の巡回を個人契約で動かさないときの理由 (personalContractLaunchRefusal)。 動かせるなら null。 */
  personalContractRefusal: string | null;
  budget: AutoLoopBudgetState;
}): AutoLoopEffectiveState {
  const codes: AutoLoopStopReason[] = [];
  if (input.personalContractRefusal) codes.push("separate_account_route_missing");
  const budget = budgetStopReason(input.budget);
  if (budget) codes.push(budget);
  if (codes.length === 0 && !input.schedulerRunning) codes.push("scheduler_not_running");
  return {
    running: input.schedulerRunning && codes.length === 0,
    reasons: codes.map((code) => ({ code, text: AUTO_LOOP_STOP_TEXT[code] })),
  };
}
