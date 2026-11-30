import type { DiscussionAudience } from "./question-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:30ee82e0 */
import augurContract_d8fc894a from './answer-reaction-policy.contract.js'; /* augur-inject:contract-predicate:6e6048fa */

export function planDiscussionReply(
  question: DiscussionAudience | "none" | null,
): { audience: DiscussionAudience; emoji: "🤖" } | null {
  return question === "ai" || question === "human" ? { audience: question, emoji: "🤖" } : null;
}
// @ts-expect-error augur-inject
planDiscussionReply = contract(planDiscussionReply, { ...augurContract_d8fc894a, contractId: 'team-discussion-answer-C-636', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-reaction-policy.ts:3', rule: 'contract-wrap', id: 'd8fc894a' }); /* augur-inject:contract-wrap:d8fc894a */
