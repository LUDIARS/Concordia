/**
 * GLab-UnityHub の保管庫の期限の消去と人単位の書き出し・削除 (spec/data/log-retention.md §8.5)。
 *
 * | 対象 | 消し方 | 期間 (起点) |
 * | --- | --- | --- |
 * | 仕様の下書きの本文 (`body`、 LLM の生成) | 空にする | 判定 (accepted / rejected) から 90 日 |
 * | 人の審査コメント (`review_comment`) | NULL | 30 日 (最後の更新から) |
 * | 審査した人 (`reviewed_by`) | NULL | 180 日 (最後の更新から) |
 * | 下書きの行 | 消す | 1 年 (最後の更新から) |
 * | トークン | 消す | 期限切れか失効から 180 日 |
 * | 監査のマスク済み IP と国 | NULL | 30 日 |
 * | 監査の行 | 消す | 180 日 |
 * | 仕様のジョブ | 消す | 終わってから 30 日 |
 * | カリオペ | 置き換え (期限なし。 人の発言を持たない) | — |
 *
 * 時刻は ISO 8601 の文字列なので、 cutoff も `toISOString` で作って文字列で比べる (hub-db.ts)。
 *
 * SRP: 期限と人単位の SQL だけ。 期間は src/retention/side-store-retention.ts。
 */

import type { DbPort } from "../../db/port/types.js";

export const REDACTED_GLAB_USER = "redacted";

const iso = (ms: number): string => new Date(ms).toISOString();

export class GlabUnityHubRetentionRepo {
  constructor(private readonly db: DbPort) {}

  private async changes(sql: string, params: ReadonlyArray<string | number | null>): Promise<number> {
    return (await this.db.exec(sql, params)).changes;
  }

  clearDecidedDraftBodies(cutoffMs: number, limit: number): Promise<number> {
    return this.changes(`UPDATE glab_unity_spec_drafts SET body = '' WHERE id IN (
      SELECT id FROM glab_unity_spec_drafts WHERE status <> 'draft' AND body <> '' AND updated_at < ? LIMIT ?)`, [iso(cutoffMs), limit]);
  }

  clearReviewComments(cutoffMs: number, limit: number): Promise<number> {
    return this.changes(`UPDATE glab_unity_spec_drafts SET review_comment = NULL WHERE id IN (
      SELECT id FROM glab_unity_spec_drafts WHERE review_comment IS NOT NULL AND updated_at < ? LIMIT ?)`, [iso(cutoffMs), limit]);
  }

  clearReviewers(cutoffMs: number, limit: number): Promise<number> {
    return this.changes(`UPDATE glab_unity_spec_drafts SET reviewed_by = NULL WHERE id IN (
      SELECT id FROM glab_unity_spec_drafts WHERE reviewed_by IS NOT NULL AND updated_at < ? LIMIT ?)`, [iso(cutoffMs), limit]);
  }

  deleteDrafts(cutoffMs: number, limit: number): Promise<number> {
    return this.changes(`DELETE FROM glab_unity_spec_drafts WHERE id IN (
      SELECT id FROM glab_unity_spec_drafts WHERE updated_at < ? LIMIT ?)`, [iso(cutoffMs), limit]);
  }

  deleteEndedTokens(cutoffMs: number, limit: number): Promise<number> {
    const cutoff = iso(cutoffMs);
    return this.changes(`DELETE FROM glab_unity_tokens WHERE id IN (
      SELECT id FROM glab_unity_tokens WHERE (revoked_at IS NOT NULL AND revoked_at < ?) OR expires_at < ? LIMIT ?)`, [cutoff, cutoff, limit]);
  }

  clearAuditNetwork(cutoffMs: number, limit: number): Promise<number> {
    return this.changes(`UPDATE glab_unity_audit SET ip = NULL, country = NULL WHERE id IN (
      SELECT id FROM glab_unity_audit WHERE (ip IS NOT NULL OR country IS NOT NULL) AND at < ? LIMIT ?)`, [iso(cutoffMs), limit]);
  }

  deleteAudit(cutoffMs: number, limit: number): Promise<number> {
    return this.changes(`DELETE FROM glab_unity_audit WHERE id IN (SELECT id FROM glab_unity_audit WHERE at < ? LIMIT ?)`,
      [iso(cutoffMs), limit]);
  }

  deleteFinishedJobs(cutoffMs: number, limit: number): Promise<number> {
    return this.changes(`DELETE FROM glab_unity_spec_jobs WHERE id IN (
      SELECT id FROM glab_unity_spec_jobs WHERE done_at IS NOT NULL AND done_at < ? LIMIT ?)`, [iso(cutoffMs), limit]);
  }

  /** その人のトークン (ハッシュは出さない)・監査・審査した下書き。 */
  async exportPerson(discordUserId: string): Promise<Record<"glab_unity_tokens" | "glab_unity_audit" | "glab_unity_spec_drafts", Array<Record<string, unknown>>>> {
    return {
      glab_unity_tokens: await this.db.query(`SELECT display_prefix, label, guild_id, created_at, expires_at, last_used_at, revoked_at
        FROM glab_unity_tokens WHERE discord_user_id = ? ORDER BY created_at`, [discordUserId]),
      glab_unity_audit: await this.db.query(`SELECT at, kind, country, ip, operation, result, detail
        FROM glab_unity_audit WHERE discord_user_id = ? ORDER BY id`, [discordUserId]),
      glab_unity_spec_drafts: await this.db.query(`SELECT id, project, repo, pr_number, status, review_comment, updated_at
        FROM glab_unity_spec_drafts WHERE reviewed_by = ? ORDER BY updated_at`, [discordUserId]),
    };
  }

  /** その人のトークンを消し (接続中の WS は次の要求で切れる)、 監査と下書きからその人を落とす。 1 つのトランザクションで行う。 */
  async erasePerson(discordUserId: string): Promise<Record<"glab_unity_tokens" | "glab_unity_audit" | "glab_unity_spec_drafts", number>> {
    return this.db.transaction(async (tx) => ({
      glab_unity_tokens: (await tx.exec(`DELETE FROM glab_unity_tokens WHERE discord_user_id = ?`, [discordUserId])).changes,
      glab_unity_audit: (await tx.exec(
        `UPDATE glab_unity_audit SET discord_user_id = ?, ip = NULL, country = NULL, detail = NULL WHERE discord_user_id = ?`,
        [REDACTED_GLAB_USER, discordUserId])).changes,
      glab_unity_spec_drafts: (await tx.exec(
        `UPDATE glab_unity_spec_drafts SET reviewed_by = NULL, review_comment = NULL WHERE reviewed_by = ?`, [discordUserId])).changes,
    }), { mode: "write" });
  }
}
