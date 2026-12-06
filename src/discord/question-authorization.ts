/**
 * AI の質問カードに誰が答えられるか (純関数)。
 *
 * 質問への回答は Cc の持ち主だけが行える (owner-authority-principles.md 原則 6、
 * 設計 v0.3 第 3 部「承認と回答」)。 自動ループの質問は、 自動ループを管理できる人
 * (持ち主) が、 質問を出したチャンネルから答えたときだけ通す。 Actio トリアージの質問は、
 * さらにトリアージが動ける (本社で有効) ときだけ通す。
 */

import { AUTO_LOOP_QUESTION_OWNER } from "../auto-loop/human-gate.js";
import { TRIAGE_QUESTION_OWNER } from "../taskflow/triage-runtime.js";

export interface QuestionAnswerAttempt {
  /** 質問の持ち主 (session_id。 自動ループは AUTO_LOOP_QUESTION_OWNER)。 */
  questionSessionId: string;
  /** 質問を投稿したチャンネル。 */
  questionChannelId: string | null;
  /** 押した人と、 押したチャンネル。 */
  userId: string;
  channelId: string | null;
}

export interface QuestionAnswerJudges {
  /** 押した人が Cc の持ち主か。 未注入なら誰も持ち主でない (fail-closed)。 */
  isOwnerUser?: (userId: string) => boolean;
  /** 自動ループを管理できるか。 未注入なら誰も管理できない。 */
  canManageAutoLoop?: (userId: string) => boolean;
  /** トリアージの質問に答えられる状態か (本社で有効)。 未注入なら答えられない。 */
  canRunTriage?: () => boolean;
}

export function mayAnswerQuestion(attempt: QuestionAnswerAttempt, judges: QuestionAnswerJudges): boolean {
  const userId = attempt.userId.trim();
  if (!userId) return false;
  const sameChannel = attempt.channelId === attempt.questionChannelId;
  if (attempt.questionSessionId === TRIAGE_QUESTION_OWNER) {
    return judges.canRunTriage?.() === true && judges.canManageAutoLoop?.(userId) === true && sameChannel;
  }
  if (attempt.questionSessionId === AUTO_LOOP_QUESTION_OWNER) {
    return judges.canManageAutoLoop?.(userId) === true && sameChannel;
  }
  return judges.isOwnerUser?.(userId) === true;
}
