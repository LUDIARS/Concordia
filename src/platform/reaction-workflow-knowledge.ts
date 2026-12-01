/**
 * 📚 = ナレッジフローの起動に予約したリアクション。
 *
 * リアクションワークフローの操作ではないので WorkflowAction を持たない。 受け口はナレッジフローが
 * 持ち、ここは「他の操作に割り当てさせない」ための判定だけを持つ。
 *
 * @implements SPEC-RWF-KNOWLEDGE-RESERVED
 */

import { normalizeWorkflowEmoji } from "./reaction-workflow-plan.js";

export const KNOWLEDGE_INTAKE_EMOJI = "📚";

/** Slack の `reaction_added` が渡す絵文字名。 */
export const KNOWLEDGE_INTAKE_SLACK_REACTION = "books";

/** 異体字セレクタと肌色 modifier の有無は同一視する。 */
export function isKnowledgeIntakeEmoji(emoji: string): boolean {
  return normalizeWorkflowEmoji(emoji) === KNOWLEDGE_INTAKE_EMOJI;
}
