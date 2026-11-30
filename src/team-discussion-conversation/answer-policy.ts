import type { DiscussionAudience } from "./question-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:cbca5ab5 */
import augurContract_4a08d164 from './answer-policy.contract.js';
import augurContract_a4d832c6 from './answer-opinion.contract.js'; /* augur-inject:contract-predicate:2c39eba7 */ /* augur-inject:contract-predicate:bab63723 */

const isShortText = (value: unknown, max: number): value is string =>
  typeof value === "string" && !!value.trim() && value.trim().length <= max;

export function discussionOpinion(value: unknown, audience: DiscussionAudience): string | null {
  return audience === "ai" && isShortText(value, 240) ? `AI の意見\n${value.trim()}` : null;
}
// @ts-expect-error augur-inject
discussionOpinion = contract(discussionOpinion, { ...augurContract_a4d832c6, contractId: 'team-discussion-answer-C-632', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-policy.ts:8', rule: 'contract-wrap', id: 'a4d832c6' }); /* augur-inject:contract-wrap:a4d832c6 */

export function composeDiscussionAnswer(output: string, material: string, audience: DiscussionAudience): string | null {
  let raw: unknown;
  try { raw = JSON.parse(output); } catch { return null; }
  if (!raw || typeof raw !== "object") return null;
  const { answer, excerpts, followUp, opinion } = raw as Record<string, unknown>;
  if (!Array.isArray(excerpts) || excerpts.length > 3 || !excerpts.every(
    excerpt => isShortText(excerpt, 240) && material.includes(excerpt.trim()),
  )) return null;
  if (answer !== null && (!isShortText(answer, 650) || !excerpts.length)) return null;
  if (followUp !== null && !isShortText(followUp, 240)) return null;
  if (answer === null && followUp === null) return null;

  const sections: string[] = [];
  if (typeof answer === "string") sections.push(answer.trim());
  if (typeof followUp === "string") sections.push(`Notion のまとめには記載がありません。確認事項: ${followUp.trim()}`);
  if (excerpts.length) sections.push("Notion の該当箇所\n" + [...new Set(excerpts.map(value => value.trim()))].join("\n\n"));
  const formattedOpinion = discussionOpinion(opinion, audience);
  if (formattedOpinion) sections.push(formattedOpinion);
  if (audience === "human") sections.push("最終判断は当事者にお願いします。");
  return sections.join("\n\n");
}
// @ts-expect-error augur-inject
composeDiscussionAnswer = contract(composeDiscussionAnswer, { ...augurContract_4a08d164, contractId: 'team-discussion-answer-C-630', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-policy.ts:6', rule: 'contract-wrap', id: '4a08d164' }); /* augur-inject:contract-wrap:4a08d164 */
