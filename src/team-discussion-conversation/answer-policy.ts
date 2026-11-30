import type { DiscussionAudience } from "./question-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:cbca5ab5 */
import augurContract_4a08d164 from './answer-policy.contract.js';
import augurContract_a4d832c6 from './answer-opinion.contract.js'; /* augur-inject:contract-predicate:2c39eba7 */ /* augur-inject:contract-predicate:bab63723 */

const isShortText = (value: unknown, max: number): value is string =>
  typeof value === "string" && !!value.trim() && value.trim().length <= max;

export interface DiscussionMaterial {
  pageId: string;
  title: string;
  text: string;
}

export type DiscussionAnswer =
  | { kind: "none" | "invalid" }
  | { kind: "reply"; content: string };

export function discussionOpinion(value: unknown, audience: DiscussionAudience): string | null {
  return audience === "ai" && isShortText(value, 240) ? `AI の意見\n${value.trim()}` : null;
}
// @ts-expect-error augur-inject
discussionOpinion = contract(discussionOpinion, { ...augurContract_a4d832c6, contractId: 'team-discussion-answer-C-632', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-policy.ts:8', rule: 'contract-wrap', id: 'a4d832c6' }); /* augur-inject:contract-wrap:a4d832c6 */

export function composeDiscussionAnswer(
  output: string, material: readonly DiscussionMaterial[], audience: DiscussionAudience,
): DiscussionAnswer {
  let raw: unknown;
  try { raw = JSON.parse(output); } catch { return { kind: "invalid" }; }
  if (!raw || typeof raw !== "object") return { kind: "invalid" };
  const { answer, excerpts, opinion } = raw as Record<string, unknown>;
  if (!Array.isArray(excerpts) || excerpts.length > 3) return { kind: "invalid" };
  const formattedOpinion = discussionOpinion(opinion, audience);
  if (answer === null) return formattedOpinion ? { kind: "reply", content: formattedOpinion } : { kind: "none" };
  if (!isShortText(answer, 650) || !excerpts.length) return { kind: "invalid" };

  const citations = new Set<string>();
  for (const excerpt of excerpts) {
    if (!excerpt || typeof excerpt !== "object") return { kind: "invalid" };
    const { pageId, text } = excerpt as Record<string, unknown>;
    if (!isShortText(text, 240)) return { kind: "invalid" };
    const quote = text.trim();
    const page = material.find(source => source.pageId === pageId && source.text.includes(quote));
    if (!page) return { kind: "invalid" };
    citations.add(`${page.title}\n${quote}`);
  }
  const sections = [answer.trim(), "Notion の該当箇所\n" + [...citations].join("\n\n")];
  if (formattedOpinion) sections.push(formattedOpinion);
  const content = sections.join("\n\n");
  return content.length <= 2000 ? { kind: "reply", content } : { kind: "invalid" };
}
// @ts-expect-error augur-inject
composeDiscussionAnswer = contract(composeDiscussionAnswer, { ...augurContract_4a08d164, contractId: 'team-discussion-answer-C-630', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-policy.ts:6', rule: 'contract-wrap', id: '4a08d164' }); /* augur-inject:contract-wrap:4a08d164 */
