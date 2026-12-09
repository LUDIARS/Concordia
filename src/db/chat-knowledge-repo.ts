import { queryOne } from "./port/db-port.js";
/**
 * 巡回チャットの知識の永続 (spec/feature/patrol-chat.md「知識」、 migration 142)。
 * - 断片: 出典 (種類・題・URL / リポ・パス)・公開範囲・更新時刻を持つ。 同じ doc_key の断片はまとめて置き換える
 * - 取り込みの状態: 種類ごとに最終試行・最終成功・失敗理由・差分取得の起点
 */

import type { DbPort, DbQueryable } from "./port/types.js";
import {
  NOTION_SUMMARY_SEQ,
  type KnowledgeChunk,
  type KnowledgeDocType,
  type KnowledgeScope,
  type KnowledgeSourceKind,
} from "../rules/knowledge-types.js";

export interface KnowledgeChunkInput {
  doc_type: KnowledgeDocType;
  doc_key: string;
  seq: number;
  title: string;
  url: string | null;
  repo: string | null;
  path: string | null;
  scope: KnowledgeScope;
  body: string;
  source_updated_at: number | null;
}

export interface KnowledgeSourceRow {
  source_kind: KnowledgeSourceKind;
  last_attempt_at: number | null;
  last_success_at: number | null;
  last_error: string | null;
  cursor: string | null;
}

export interface KnowledgeCountRow {
  source_kind: KnowledgeSourceKind;
  doc_type: KnowledgeDocType;
  scope: KnowledgeScope;
  chunks: number;
  docs: number;
}

export class ChatKnowledgeRepo {
  constructor(private readonly db: DbPort) {}

  /** 種類の断片を丸ごと置き換える (全件取得のとき)。 */
  async replaceAll(kind: KnowledgeSourceKind, chunks: KnowledgeChunkInput[], fetchedAt: number): Promise<void> {
    await this.db.transaction(async (tx) => {
      await tx.exec(`DELETE FROM chat_knowledge_chunks WHERE source_kind = ?`, [kind]);
      await this.insertMany(tx, kind, chunks, fetchedAt);
    }, { mode: "write" });
  }

  /** 届いた文書 (doc_key) の断片だけを置き換える (差分取得のとき)。 */
  async replaceDocs(kind: KnowledgeSourceKind, docKeys: string[], chunks: KnowledgeChunkInput[], fetchedAt: number): Promise<void> {
    await this.db.transaction(async (tx) => {
      for (const key of new Set(docKeys)) await tx.exec(`DELETE FROM chat_knowledge_chunks WHERE source_kind = ? AND doc_key = ?`, [kind, key]);
      await this.insertMany(tx, kind, chunks, fetchedAt);
    }, { mode: "write" });
  }

  /** doc_key が keep に無い断片を消す (keep は種類の中で残す文書の全部)。 */
  async retainDocs(kind: KnowledgeSourceKind, keep: readonly string[]): Promise<number> {
    const set = new Set(keep);
    const keys = (await this.db.query<{ doc_key: string }>(`SELECT DISTINCT doc_key FROM chat_knowledge_chunks WHERE source_kind = ?`, [kind]))
      .map((r) => r.doc_key).filter((k) => !set.has(k));
    if (keys.length === 0) return 0;
    await this.db.transaction(async (tx) => {
      for (const key of keys) await tx.exec(`DELETE FROM chat_knowledge_chunks WHERE source_kind = ? AND doc_key = ?`, [kind, key]);
    }, { mode: "write" });
    return keys.length;
  }

  /** 1 文書の断片 (seq 順)。 */
  async docChunks(docKey: string): Promise<KnowledgeChunk[]> {
    return await this.db.query<KnowledgeChunk>(`SELECT * FROM chat_knowledge_chunks WHERE doc_key = ? ORDER BY seq`, [docKey]);
  }

  /** 文書ごとの代表の断片 (要約の断片があればそれ、 無ければ seq の最小)。 隣のページの補助取得に使う。 */
  async leadChunks(docKeys: readonly string[]): Promise<KnowledgeChunk[]> {
    const out: KnowledgeChunk[] = [];
    for (const key of docKeys) {
      const chunks = await this.docChunks(key);
      const lead = chunks.find((c) => c.seq === NOTION_SUMMARY_SEQ) ?? chunks[0];
      if (lead) out.push(lead);
    }
    return out;
  }

  /** 1 件の断片を書く (Notion のページの要約の断片)。 */
  async upsertChunk(kind: KnowledgeSourceKind, chunk: KnowledgeChunkInput, fetchedAt: number): Promise<void> {
    await this.insertMany(this.db, kind, [chunk], fetchedAt);
  }

  private async insertMany(db: DbQueryable, kind: KnowledgeSourceKind, chunks: KnowledgeChunkInput[], fetchedAt: number): Promise<void> {
    for (const c of chunks) {
      await db.exec(`
      INSERT INTO chat_knowledge_chunks
        (source_kind, doc_type, doc_key, seq, title, url, repo, path, scope, body, source_updated_at, fetched_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      ON CONFLICT(doc_key, seq) DO UPDATE SET
        source_kind = excluded.source_kind, doc_type = excluded.doc_type, title = excluded.title, url = excluded.url,
        repo = excluded.repo, path = excluded.path, scope = excluded.scope, body = excluded.body,
        source_updated_at = excluded.source_updated_at, fetched_at = excluded.fetched_at
    `, [kind, c.doc_type, c.doc_key, c.seq, c.title, c.url, c.repo, c.path, c.scope, c.body, c.source_updated_at, fetchedAt]);
    }
  }

  /** 選択の対象。 `public` だけを求められたら hq の断片は読まない。 */
  async list(opts: { publicOnly: boolean }): Promise<KnowledgeChunk[]> {
    const where = opts.publicOnly ? `WHERE scope = 'public'` : "";
    return await this.db.query<KnowledgeChunk>(`SELECT * FROM chat_knowledge_chunks ${where} ORDER BY doc_key, seq`);
  }

  async counts(): Promise<KnowledgeCountRow[]> {
    return await this.db.query<KnowledgeCountRow>(`
      SELECT source_kind, doc_type, scope, COUNT(*) AS chunks, COUNT(DISTINCT doc_key) AS docs
      FROM chat_knowledge_chunks GROUP BY source_kind, doc_type, scope ORDER BY source_kind, doc_type, scope
    `);
  }

  async source(kind: KnowledgeSourceKind): Promise<KnowledgeSourceRow | null> {
    return (await queryOne<KnowledgeSourceRow>(this.db, `SELECT * FROM chat_knowledge_sources WHERE source_kind = ?`, [kind])) ?? null;
  }

  async markAttempt(kind: KnowledgeSourceKind, at: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO chat_knowledge_sources (source_kind, last_attempt_at) VALUES (?, ?)
      ON CONFLICT(source_kind) DO UPDATE SET last_attempt_at = excluded.last_attempt_at
    `, [kind, at]);
  }

  async markSuccess(kind: KnowledgeSourceKind, cursor: string | null, at: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO chat_knowledge_sources (source_kind, last_attempt_at, last_success_at, last_error, cursor) VALUES (?, ?, ?, NULL, ?)
      ON CONFLICT(source_kind) DO UPDATE SET
        last_attempt_at = excluded.last_attempt_at, last_success_at = excluded.last_success_at, last_error = NULL, cursor = excluded.cursor
    `, [kind, at, at, cursor]);
  }

  /** 失敗理由だけを残す。 断片と最終成功・差分の起点は前回のまま。 */
  async markFailure(kind: KnowledgeSourceKind, error: string, at: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO chat_knowledge_sources (source_kind, last_attempt_at, last_error) VALUES (?, ?, ?)
      ON CONFLICT(source_kind) DO UPDATE SET last_attempt_at = excluded.last_attempt_at, last_error = excluded.last_error
    `, [kind, at, error]);
  }
}
