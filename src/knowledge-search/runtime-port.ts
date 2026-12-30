/**
 * ナレッジ検索の runtime の形 (型だけ)。
 *
 * 組み立て (runtime.ts) は composition root だけが読む。 Slack の入口のように、 組み立て済みの
 * runtime を受け取って使う側はこの型だけを読む (spec/feature/module-manifest.md §3)。
 */

import type { runKnowledgeSearch, KnowledgeSearchInput, SearchReplyPort } from "./search-use-case.js";
import type { TrialOutcome, TrialSpawnPort } from "./trial.js";

export interface KnowledgeSearchRuntime {
  search(input: KnowledgeSearchInput, reply: SearchReplyPort): ReturnType<typeof runKnowledgeSearch>;
  /** タグ付与を 1 回進める。 */
  tagTick(): Promise<number>;
  /** 「セッションを起動して試す」 (KS-11)。 */
  trial(input: { requestId: number; authorized: boolean }, spawner: TrialSpawnPort): Promise<TrialOutcome>;
}
