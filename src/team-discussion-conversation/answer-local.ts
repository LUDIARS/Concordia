import type { DbQueryable } from "../db/port/types.js";
import { loadCorpus, type CachedCorpusScope } from "../knowledge-search/corpus.js";
import { rankDocuments } from "../knowledge-search/rank.js";
import type { DiscussionMaterial } from "./answer-policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:dbdbe67a */
import augurContract_7d1c5d44 from './answer-local.contract.js'; /* augur-inject:contract-predicate:5aba8765 */

const limits = { limit: 3, maxBytes: 24_000 };

export async function readDiscussionLocalMaterial(db: DbQueryable, question: string, scope: CachedCorpusScope): Promise<DiscussionMaterial[]> {
  const docs = (await loadCorpus(db, scope))
    .filter(doc => doc.title.trim() && doc.body.trim())
    .map(doc => ({ ...doc, okf: doc.intrinsicOkf }));
  return rankDocuments(question, docs, limits).map(({ doc }) => ({
    pageId: `cache:${doc.docKey}`,
    title: doc.title.trim().slice(0, 100),
    text: doc.body,
    url: doc.url,
  }));
}
// @ts-expect-error augur-inject
readDiscussionLocalMaterial = contract(readDiscussionLocalMaterial, { ...augurContract_7d1c5d44, contractId: 'team-discussion-answer-C-650', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-local.ts:8', rule: 'contract-wrap', id: '7d1c5d44' }); /* augur-inject:contract-wrap:7d1c5d44 */
