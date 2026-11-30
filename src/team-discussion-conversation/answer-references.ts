import type { DiscussionMaterial } from "./answer-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:75e899eb */
import augurContract_472bae0f from './answer-references.contract.js'; /* augur-inject:contract-predicate:73db380a */

const heading = "\n\n参考になりそうな資料";

function readLine(value: unknown, max: number): string | null {
  if (typeof value !== "string" || /[\r\n\u2028\u2029]/.test(value)) return null;
  const line = value.trim();
  return line && line.length <= max ? line : null;
}

export function appendDiscussionReferences(content: string, value: unknown, material: readonly DiscussionMaterial[]): string {
  if (!content || !Array.isArray(value)) return content;
  const grounded: { title: string; line: string }[] = [];
  const general: typeof grounded = [];
  for (const item of value) {
    if (!item || typeof item !== "object") continue;
    const { title: rawTitle, relevance: rawRelevance, sourcePageId } = item as Record<string, unknown>;
    const title = readLine(rawTitle, 100);
    const relevance = readLine(rawRelevance, 100);
    if (!title || !relevance) continue;
    if (sourcePageId === null) {
      general.push({ title, line: `- ${title}（一般の提案） — ${relevance}` });
      continue;
    }
    const source = material.find(doc => doc.pageId === sourcePageId && doc.text.includes(title));
    if (!source) continue;
    const name = source.title.replace(/\s+/g, " ").trim();
    grounded.push({ title, line: `- ${title}（資料: ${name}） — ${relevance}` });
  }

  const seen = new Set<string>();
  let suffix = heading;
  for (const { title, line } of [...grounded, ...general]) {
    const key = title.normalize("NFKC").toLowerCase();
    if (seen.has(key) || content.length + suffix.length + line.length + 1 > 2000) continue;
    suffix += `\n${line}`;
    seen.add(key);
    if (seen.size === 3) break;
  }
  return seen.size ? content + suffix : content;
}
// @ts-expect-error augur-inject
appendDiscussionReferences = contract(appendDiscussionReferences, { ...augurContract_472bae0f, contractId: 'team-discussion-answer-C-651', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-references.ts:11', rule: 'contract-wrap', id: '472bae0f' }); /* augur-inject:contract-wrap:472bae0f */
