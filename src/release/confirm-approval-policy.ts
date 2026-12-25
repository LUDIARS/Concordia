/**
 * 確認フローの操作 (start / ok / ng) を行う人の決め方 (純関数)。
 *
 * - 人は、 確かめられた経路だけから決める。 本文の名乗りは記録の表示にだけ使う。
 *   - Bot (内部トークンの付いた要求): gateway が確かめた Discord の利用者。
 *   - それ以外: 管理トークンが一致した要求。 principal は `admin-token` の 1 つ。
 * - main への反映に要る承認の決まりは approvalAccepted だけに置く。 既定は 1 人で両方できる形 (個人で使う)。
 *   組織で使うときは env で「始めた人とは別の人」に限る。 だれが行ったかの記録は、 どちらの形でも同じ。
 *
 * spec/feature/develop-confirm-flow.md §6。
 */

import type { AdminActorDecision } from "../admin/admin-actor.js";

export const ADMIN_TOKEN_PRINCIPAL = "admin-token";

/** 1 で、 OK を始めた人とは別の人に限る。 */
export const SEPARATE_APPROVER_ENV = "CONCORDIA_CONFIRM_SEPARATE_APPROVER";

/** 未設定・空・0 なら 1 人で両方できる。 ほかの値は、 書き間違いも含めて「別の人が必要」とする (fail-closed)。 */
export function separateApproverFromEnv(env: NodeJS.ProcessEnv = process.env): boolean {
  const value = env[SEPARATE_APPROVER_ENV]?.trim() ?? "";
  return value !== "" && value !== "0";
}

const DISCORD_PRINCIPAL = /^discord:\d{1,25}$/;

export type ConfirmOperator =
  | { allowed: true; principal: string }
  | Extract<AdminActorDecision, { allowed: false }>;

export function resolveConfirmOperator(input: {
  /** 本文の session_id。 */
  claimed: string | null;
  /** 内部トークンが一致したか。 */
  internalVerified: boolean;
  /** 管理トークンの判定。 */
  adminToken: AdminActorDecision;
}): ConfirmOperator {
  if (input.internalVerified && input.claimed && DISCORD_PRINCIPAL.test(input.claimed)) {
    return { allowed: true, principal: input.claimed };
  }
  return input.adminToken.allowed ? { allowed: true, principal: ADMIN_TOKEN_PRINCIPAL } : input.adminToken;
}

/** 始めた人 (行ごとの記録) に対して、 この人の OK を受けるか。 分ける形では、 始めた人が 1 人に定まり、 それとは別の人だけ。 */
export function approvalAccepted(startedBy: ReadonlyArray<string | null>, approver: string, separateApprover: boolean): boolean {
  if (!separateApprover) return true;
  const starters = new Set(startedBy.filter(Boolean));
  return starters.size === 1 && !starters.has(approver);
}
