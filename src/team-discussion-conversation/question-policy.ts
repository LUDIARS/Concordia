import { contract } from './ontime-runtime.js'; /* augur-inject:import:e707f205 */
import augurContract_9bd2aa97 from './question-policy.contract.js'; /* augur-inject:contract-predicate:69a8493e */
export type DiscussionAudience = "ai" | "human";

export function parseDiscussionQuestion(output: string, ok: boolean): DiscussionAudience | "none" | null {
  if (!ok) return null;
  const label = output.trim();
  return label === "ai" || label === "human" || label === "none" ? label : null;
}
// @ts-expect-error augur-inject
parseDiscussionQuestion = contract(parseDiscussionQuestion, { ...augurContract_9bd2aa97, contractId: 'team-discussion-answer-C-629', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/question-policy.ts:3', rule: 'contract-wrap', id: '9bd2aa97' }); /* augur-inject:contract-wrap:9bd2aa97 */
