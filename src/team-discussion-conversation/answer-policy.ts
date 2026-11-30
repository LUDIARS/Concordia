import type { DiscussionAudience } from "./question-policy.js";
import { appendDiscussionReferences } from "./answer-references.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:cbca5ab5 */
import augurContract_4a08d164 from './answer-policy.contract.js';
import augurContract_a4d832c6 from './answer-opinion.contract.js'; /* augur-inject:contract-predicate:2c39eba7 */ /* augur-inject:contract-predicate:bab63723 */

const isShortText = (value: unknown, max: number): value is string =>
  typeof value === "string" && !!value.trim() && value.trim().length <= max;

export interface DiscussionMaterial {
  pageId: string;
  title: string;
  text: string;
  url?: string | null;
}

function citationUrl(value: string | null | undefined): string | null {
  if (!value || /[<>\s]/u.test(value)) return null;
  const url = URL.parse(value);
  return url && (url.protocol === "https:" || url.protocol === "http:") && !url.username && !url.password
    ? url.href : null;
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
  const { answer, excerpts, opinion, references } = raw as Record<string, unknown>;
  if (!Array.isArray(excerpts) || excerpts.length > 3) return { kind: "invalid" };
  const formattedOpinion = discussionOpinion(opinion, audience);
  if (answer === null) return formattedOpinion
    ? { kind: "reply", content: appendDiscussionReferences(formattedOpinion, references, material) }
    : { kind: "none" };
  if (!isShortText(answer, 650) || !excerpts.length) return { kind: "invalid" };

  const citations = new Map<string, string | null>();
  let citesCache = false;
  for (const excerpt of excerpts) {
    if (!excerpt || typeof excerpt !== "object") return { kind: "invalid" };
    const { pageId, text } = excerpt as Record<string, unknown>;
    if (!isShortText(text, 240)) return { kind: "invalid" };
    const quote = text.trim();
    const page = material.find(source => source.pageId === pageId && source.text.includes(quote));
    if (!page) return { kind: "invalid" };
    citesCache ||= page.pageId.startsWith("cache:");
    citations.set(`${page.title}\n${quote}`, citationUrl(page.url));
  }
  const heading = citesCache ? "資料の該当箇所" : "Notion の該当箇所";
  const format = (sources: readonly string[]) => [answer.trim(), `${heading}\n${sources.join("\n\n")}`, formattedOpinion]
    .filter(Boolean).join("\n\n");
  const plain = format([...citations.keys()]);
  if (plain.length > 2000) return { kind: "invalid" };
  let available = 2000 - plain.length;
  const content = format([...citations].map(([quote, url]) => {
    if (!url || url.length + 3 > available) return quote;
    available -= url.length + 3;
    return `${quote}\n<${url}>`;
  }));
  return { kind: "reply", content: appendDiscussionReferences(content, references, material) };
}
// @ts-expect-error augur-inject
composeDiscussionAnswer = contract(composeDiscussionAnswer, { ...augurContract_4a08d164, contractId: 'team-discussion-answer-C-630', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-policy.ts:6', rule: 'contract-wrap', id: '4a08d164' }); /* augur-inject:contract-wrap:4a08d164 */
