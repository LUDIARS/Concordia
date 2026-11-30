import type { DiscussionMaterial } from "./answer-policy.js";

const normalize = (id: unknown): string | null => typeof id === "string" ? id.replaceAll("-", "").toLowerCase() : null;

export default {
  post(result: DiscussionMaterial[] | null, output: string, rootPageIds: readonly string[]): boolean {
    let raw: { articles?: { id?: string; ancestorIds?: string[] }[] } | null;
    try { raw = JSON.parse(output); } catch { return result === null; }
    if (!Array.isArray(raw?.articles)) return result === null;
    return result !== null && result.length <= 3 && new Set(result.map(page => page.pageId)).size === result.length
      && result.every(page => !rootPageIds.includes(page.pageId) && page.title.length > 0 && page.text.length > 0
        && raw.articles!.some(article => normalize(article?.id) === page.pageId && Array.isArray(article.ancestorIds)
          && article.ancestorIds.some(id => rootPageIds.some(root => root === normalize(id)))));
  },
};
