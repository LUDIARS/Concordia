/**
 * 検索要求の台帳 (spec/feature/slack-knowledge-search.md KS-2)。
 *
 * 要求の同一性は (team, channel, 起点 ts) または ワークフローの実行 ID。 同じ鍵は 1 回だけ受け付け、
 * 再送では既存の要求を返す。 状態: received → answered / no_hits / failed / usage。
 * SRP: knowledge_search_requests の読み書きだけ。
 */

import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import { createsFirstUseTables } from "../db/port/lazy-schema.js";

export type SearchRequestState = "received" | "answered" | "no_hits" | "failed" | "usage";

export interface SearchRequest {
  id: number;
  requestKey: string;
  query: string;
  state: SearchRequestState;
}

export function knowledgeSearchRequestStore(db: DbQueryable) {
  // 表は台帳 (migration 181・Postgres の baseline) が作る。 migration を当てていない SQLite のために、 初回の利用でも作る
  // (spec/design/db-port.md §15.7)。 Postgres では作らない。
  let ready: Promise<unknown> | null = createsFirstUseTables(db) ? null : Promise.resolve();
  const ensureTable = (): Promise<unknown> => (ready ??= db.exec(`CREATE TABLE IF NOT EXISTS knowledge_search_requests (
    id INTEGER PRIMARY KEY, request_key TEXT NOT NULL UNIQUE, channel TEXT NOT NULL, thread_ts TEXT,
    user_id TEXT, query TEXT NOT NULL, state TEXT NOT NULL, hits INTEGER NOT NULL DEFAULT 0,
    error TEXT, trial_context TEXT, received_at INTEGER NOT NULL, finished_at INTEGER)`)
    .catch((err: unknown) => { ready = null; throw err; }));
  const toRequest = (row: { id: number; request_key: string; query: string; state: SearchRequestState }): SearchRequest =>
    ({ id: row.id, requestKey: row.request_key, query: row.query, state: row.state });
  return {
    /** 要求を保存する。 新規なら created=true。 既にあれば保存済みの要求を返す。 */
    async claim(input: { requestKey: string; channel: string; threadTs: string | null; userId: string | null; query: string; nowSec: number }): Promise<{ created: boolean; request: SearchRequest }> {
      await ensureTable();
      const result = await db.exec(`INSERT INTO knowledge_search_requests
    (request_key, channel, thread_ts, user_id, query, state, received_at) VALUES (?, ?, ?, ?, ?, 'received', ?) ON CONFLICT DO NOTHING`, [input.requestKey, input.channel, input.threadTs, input.userId, input.query, input.nowSec]);
      const row = await queryOne<{ id: number; request_key: string; query: string; state: SearchRequestState }>(db, "SELECT id, request_key, query, state FROM knowledge_search_requests WHERE request_key = ?", [input.requestKey]);
      if (!row) throw new Error(`knowledge search request was not stored: ${input.requestKey}`);
      return { created: result.changes === 1, request: toRequest(row) };
    },
    async finish(id: number, state: Exclude<SearchRequestState, "received">, hits: number, error: string | null, nowSec: number): Promise<void> {
      await ensureTable();
      await db.exec("UPDATE knowledge_search_requests SET state = ?, hits = ?, error = ?, finished_at = ? WHERE id = ? AND state = 'received'", [state, hits, error, nowSec, id]);
    },
    /** 「セッションを起動して試す」に渡すナレッジのコンテキストを保存する (KS-11)。 */
    async saveTrialContext(id: number, context: string): Promise<void> {
      await ensureTable();
      await db.exec("UPDATE knowledge_search_requests SET trial_context = ? WHERE id = ?", [context, id]);
    },
    /** 回答済みの要求の試すためのコンテキスト。 無ければ null。 */
    async trialContext(id: number): Promise<string | null> {
      await ensureTable();
      return (await queryOne<{ trial_context: string | null }>(db, "SELECT trial_context FROM knowledge_search_requests WHERE id = ? AND state = 'answered'", [id]))?.trial_context ?? null;
    },
  };
}
export type KnowledgeSearchRequestStore = ReturnType<typeof knowledgeSearchRequestStore>;
