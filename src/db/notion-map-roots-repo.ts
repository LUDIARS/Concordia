import { queryOne } from "./port/db-port.js";
/**
 * Notion 記事マップの起点ごとの状態とまとめ・全体の概観の永続 (spec/feature/patrol-chat.md「知識」の「Notion 記事マップ」、 migration 143)。
 * - 起点: ページ数・除外数・最終取得・失敗理由・まとめ (と作ったときの配下の指紋)
 * - 概観: マップ全体 (notion_map_meta の `overview`)
 * ページと辺は notion-map-repo.ts。
 */

import type { DbPort } from "./port/types.js";
import type { NotionMapOverview, NotionMapRootState } from "../rules/notion-map-types.js";

export class NotionMapRootsRepo {
  constructor(private readonly db: DbPort) {}

  async root(rootId: string): Promise<NotionMapRootState | null> {
    return (await queryOne<NotionMapRootState>(this.db, `SELECT root_id, title, pages, excluded, last_attempt_at, last_success_at, last_error, summary, summary_basis
      FROM notion_map_roots WHERE root_id = ?`, [rootId])) ?? null;
  }

  async roots(): Promise<Array<NotionMapRootState & { summary_attempted_at: number | null }>> {
    return await this.db.query<NotionMapRootState & { summary_attempted_at: number | null }>(`SELECT * FROM notion_map_roots ORDER BY root_id`);
  }

  async markRootAttempt(rootId: string, at: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO notion_map_roots (root_id, last_attempt_at) VALUES (?, ?)
      ON CONFLICT(root_id) DO UPDATE SET last_attempt_at = excluded.last_attempt_at
    `, [rootId, at]);
  }

  async markRootSuccess(rootId: string, input: { title: string; pages: number; excluded: number }, at: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO notion_map_roots (root_id, title, pages, excluded, last_attempt_at, last_success_at, last_error)
      VALUES (?, ?, ?, ?, ?, ?, NULL)
      ON CONFLICT(root_id) DO UPDATE SET title = excluded.title, pages = excluded.pages, excluded = excluded.excluded,
        last_attempt_at = excluded.last_attempt_at, last_success_at = excluded.last_success_at, last_error = NULL
    `, [rootId, input.title, input.pages, input.excluded, at, at]);
  }

  /** 失敗理由だけを残す。 ページ・辺・まとめは前回のまま。 */
  async markRootFailure(rootId: string, error: string, at: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO notion_map_roots (root_id, last_attempt_at, last_error) VALUES (?, ?, ?)
      ON CONFLICT(root_id) DO UPDATE SET last_attempt_at = excluded.last_attempt_at, last_error = excluded.last_error
    `, [rootId, at, error]);
  }

  async setRootSummary(rootId: string, summary: string, basis: string, at: number): Promise<void> {
    await this.db.exec(`UPDATE notion_map_roots SET summary = ?, summary_basis = ?, summary_attempted_at = ? WHERE root_id = ?`, [summary, basis, at, rootId]);
  }

  async markRootSummaryFailed(rootId: string, at: number): Promise<void> {
    await this.db.exec(`UPDATE notion_map_roots SET summary_attempted_at = ? WHERE root_id = ?`, [at, rootId]);
  }

  async overview(): Promise<NotionMapOverview | null> {
    const row = await queryOne<{ value: string }>(this.db, `SELECT value FROM notion_map_meta WHERE key = 'overview'`);
    if (!row) return null;
    try {
      return JSON.parse(row.value) as NotionMapOverview;
    } catch {
      return null;
    }
  }

  async setOverview(overview: NotionMapOverview): Promise<void> {
    await this.db.exec(`
      INSERT INTO notion_map_meta (key, value, updated_at) VALUES ('overview', ?, ?)
      ON CONFLICT(key) DO UPDATE SET value = excluded.value, updated_at = excluded.updated_at
    `, [JSON.stringify(overview), overview.generated_at]);
  }

  /** 設定から外れた起点の状態を消す。 */
  async dropExcept(rootIds: readonly string[]): Promise<void> {
    const keep = new Set(rootIds);
    const drop = (await this.roots()).filter((r) => !keep.has(r.root_id));
    if (drop.length === 0) return;
    await this.db.transaction(async (tx) => {
      for (const r of drop) await tx.exec(`DELETE FROM notion_map_roots WHERE root_id = ?`, [r.root_id]);
    }, { mode: "write" });
  }
}
