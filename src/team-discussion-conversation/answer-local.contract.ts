import type { CachedCorpusScope } from "../knowledge-search/corpus.js";
import type { DiscussionMaterial } from "./answer-policy.js";

/**
 * 結果の形だけを見る (DB は非同期の口なので、 観測の述語の中では読まない)。
 * Notion のページがスコープの根の下にあるかは、 読み込み (`loadCorpus`) が根で絞った時点で決まっている。
 */
export default {
  post(result: DiscussionMaterial[], _db: unknown, _question: string, scope: CachedCorpusScope): boolean {
    return result.length <= 3 && result.every(doc => {
      if (!doc.title || !doc.text) return false;
      if (/^cache:knowledge-flow:\d+:.+$/.test(doc.pageId)) return scope.includeKnowledgeFlow;
      return /^cache:notion:[a-f0-9]{32}$/.test(doc.pageId) && scope.localNotionRootPageIds.length > 0;
    });
  },
};
