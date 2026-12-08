/**
 * 組織キー予算で断る理由の符号と、 依頼者に見せる決まった文・応答の形 (純関数)。
 *
 * - 文に金額・割合・残り・上限の値を出さない。 会社・組織の段で止めたことを「上限」と言わない (CC-OKB-INV-08)。
 * - 応答: 予算で断るときは `402 budget_exhausted: <文>`、 同時数は `429 session_cap_reached: <文>`、 止めた依頼者は
 *   `403 consult_requester_blocked` (今の相談 API と同じ)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.1 の 6・§6.4
 */

export type OrgBudgetRefusalReason =
  | "stopped"
  | "blocked_requester"
  | "required_limit_missing"
  | "uncountable"
  | "requester_key_unavailable"
  | "new_requester_cap"
  | "org_tier"
  | "company_tier"
  | "self_tier"
  | "person_day"
  | "person_month"
  | "session"
  | "person_concurrency"
  | "company_concurrency";

export const ORG_BUDGET_REFUSAL_REASONS: readonly OrgBudgetRefusalReason[] = [
  "stopped", "blocked_requester", "required_limit_missing", "uncountable", "requester_key_unavailable", "new_requester_cap", "org_tier", "company_tier",
  "self_tier", "person_day", "person_month", "session", "person_concurrency", "company_concurrency",
];

export const ORG_BUDGET_TEXT = Object.freeze({
  personDay: "今日の相談の上限に達しました。明日もう一度お試しください。",
  personMonth: "今月の相談の上限に達しました。来月もう一度お試しください。",
  session: "この相談の上限に達しました。続ける場合は、新しい相談として始めてください。",
  personConcurrency: "ほかの相談が進んでいます。終わってから新しい相談を始めてください。",
  busy: "いまは相談を受け付けられません。時間をおいてもう一度お試しください。続く場合は管理者に連絡してください。",
  unavailable: "いまは相談を受け付けられません。管理者に連絡してください。",
  blocked: "この相談はお受けできません。",
});

/** 理由ごとの依頼者に見せる文。 */
export function orgBudgetRefusalText(reason: OrgBudgetRefusalReason): string {
  switch (reason) {
    case "person_day": return ORG_BUDGET_TEXT.personDay;
    case "person_month": return ORG_BUDGET_TEXT.personMonth;
    case "session": return ORG_BUDGET_TEXT.session;
    case "person_concurrency": return ORG_BUDGET_TEXT.personConcurrency;
    // 会社・組織の段 (と Cc 自身の枠・会社の同時数) で止めたことは「上限」と言わない。
    case "org_tier":
    case "company_tier":
    case "self_tier":
    case "company_concurrency":
    case "new_requester_cap":
      return ORG_BUDGET_TEXT.busy;
    case "stopped":
    case "uncountable":
    case "required_limit_missing":
    // 依頼者の鍵が読めない (照合すべき版の鍵が無い) ときは、 同じ人を新しい依頼者として数えないよう受けない (fail-closed)。
    case "requester_key_unavailable":
      return ORG_BUDGET_TEXT.unavailable;
    case "blocked_requester":
      return ORG_BUDGET_TEXT.blocked;
  }
}

export const ORG_BUDGET_EXHAUSTED = "budget_exhausted";
export const ORG_BUDGET_SESSION_CAP_REACHED = "session_cap_reached";
export const ORG_BUDGET_REQUESTER_BLOCKED = "consult_requester_blocked";

export interface OrgBudgetRefusalResponse {
  status: 402 | 403 | 429;
  /** HTTP の応答の `error`。 */
  error: string;
  text: string;
}

/** 起動前に断るときの応答の形。 */
export function orgBudgetRefusalResponse(reason: OrgBudgetRefusalReason): OrgBudgetRefusalResponse {
  const text = orgBudgetRefusalText(reason);
  if (reason === "blocked_requester") return { status: 403, error: ORG_BUDGET_REQUESTER_BLOCKED, text };
  if (reason === "person_concurrency" || reason === "company_concurrency") {
    return { status: 429, error: `${ORG_BUDGET_SESSION_CAP_REACHED}: ${text}`, text };
  }
  return { status: 402, error: `${ORG_BUDGET_EXHAUSTED}: ${text}`, text };
}
