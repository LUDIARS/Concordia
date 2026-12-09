/**
 * 同時セッション上限で起動を断った API エラー (`session_cap_reached: <文>`) から、 本人向けの文を取り出す。
 *
 * 上限そのもの (数え方・置き場・判定) は組織キー予算へ移した (spec/feature/org-key-budget.md §6.1 の 5・持ち主の判断 D8)。
 * 数えるのは組織キーのセッションだけで、 判定は組織キーで起動する経路 (相談 API の起動前の判定) が行う
 * (src/org-budget/budget-admission.ts の `person_concurrency`・`company_concurrency`)。 ここに残すのは、 チャット側が
 * 起動の API の応答を読むための形だけ。
 */

import { ORG_BUDGET_SESSION_CAP_REACHED } from "../org-budget/budget-refusal.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:11ae4dac */
import augurContract_e651ab5d from './company-session-refusal.contract.js'; /* augur-inject:contract-predicate:35b5fce7 */

/** 起動を断ったときの API エラーの接頭辞。 チャット側はこれを見て本人向けの文面を取り出す。 */
export const SESSION_CAP_ERROR_PREFIX = `${ORG_BUDGET_SESSION_CAP_REACHED}: `;

/** API エラー文字列から本人向けの文面を取り出す。 上限の拒否でなければ null。 */
export function sessionCapRefusalText(error: string): string | null {
  const at = error.indexOf(SESSION_CAP_ERROR_PREFIX);
  return at >= 0 ? error.slice(at + SESSION_CAP_ERROR_PREFIX.length) : null;
}
// @ts-expect-error augur-inject
sessionCapRefusalText = contract(sessionCapRefusalText, { ...augurContract_e651ab5d, contractId: 'cap-C-3', mode: 'observe', sample: 1, where: 'src/cost/company-session-cap.ts:21', rule: 'contract-wrap', id: 'e651ab5d' }); /* augur-inject:contract-wrap:e651ab5d */
