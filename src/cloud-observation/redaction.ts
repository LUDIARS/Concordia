/**
 * 観測の状態から本文と回答者を落とす (純関数。 spec/data/log-retention.md §8.1)。
 *
 * - 期限 (最後の受信か回答から 30 日): 工程の要約・質問・回答の本文・最後のイベントの文を空にする。
 *   回答者の Discord ID と時刻は残す (行ごと 180 日で消える)。
 * - 人単位の削除: その人の回答の本文を空にし、 回答者を `redacted` にする。
 *
 * SRP: 状態の書き換えだけ。 どの run をいつ書き換えるかは retention-repo.ts / personal-data-repo.ts。
 */

import type { ObservationState } from "./state.js";

export const REDACTED_ANSWER_AUTHOR = "redacted";

export function clearObservationBodies(state: ObservationState): ObservationState {
  const question = state.question
    ? { ...state.question, text: "", ...(state.question.answer ? { answer: { ...state.question.answer, text: "" } } : {}) }
    : null;
  return { ...state, summary: "", lastEvent: state.lastEvent ? { ...state.lastEvent, message: "" } : null, question };
}

/** その人の回答なら、 本文と回答者を落とした状態を返す。 その人の回答でなければ null。 */
export function eraseObservationAnswer(state: ObservationState, authorId: string): ObservationState | null {
  const answer = state.question?.answer;
  if (!state.question || !answer || answer.authorId !== authorId) return null;
  return { ...state, question: { ...state.question, answer: { ...answer, text: "", authorId: REDACTED_ANSWER_AUTHOR } } };
}
