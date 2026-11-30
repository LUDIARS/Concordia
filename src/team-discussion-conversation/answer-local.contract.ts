import type { Database } from "better-sqlite3";
import type { CachedCorpusScope } from "../knowledge-search/corpus.js";
import type { DiscussionMaterial } from "./answer-policy.js";

export default {
  post(result: DiscussionMaterial[], db: Database, _question: string, scope: CachedCorpusScope): boolean {
    return result.length <= 3 && result.every(doc => {
      if (!doc.title || !doc.text) return false;
      if (/^cache:knowledge-flow:\d+:.+$/.test(doc.pageId)) return scope.includeKnowledgeFlow;
      const id = /^cache:notion:([a-f0-9]{32})$/.exec(doc.pageId)?.[1];
      if (!id) return false;
      const row = db.prepare("SELECT root_id FROM notion_map_pages WHERE page_id = ?").get(id) as { root_id: string } | undefined;
      return row !== undefined && scope.localNotionRootPageIds.includes(row.root_id);
    });
  },
};
