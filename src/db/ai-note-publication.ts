import type { DbQueryable } from "./port/types.js";
import { queryOne, inWriteTransaction } from "./port/db-port.js";
import { destinationKey, type Article, type Destination, type Publication, type PublicationStore, type Receipt, type SendResult } from "../ai-notes/model.js";

interface Row extends Omit<Publication, "article" | "target" | "receipt"> { article_json: string; target_json: string; receipt_json: string | null; }
function decode(row: Row): Publication {
  const { article_json, target_json, receipt_json, ...rest } = row;
  return { ...rest, article: JSON.parse(article_json) as Article, target: JSON.parse(target_json) as Destination,
    receipt: receipt_json ? JSON.parse(receipt_json) as Receipt : null };
}

export class SqlitePublicationStore implements PublicationStore {
  constructor(private readonly db: DbQueryable) {}
  async targets(): Promise<Destination[]> {
    return (await this.db.query<{ target_json: string }>("SELECT target_json FROM ai_note_targets ORDER BY target_key"))
      .map(row => JSON.parse(row.target_json) as Destination);
  }
  async replaceTargets(targets: Destination[]): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      await tx.exec("DELETE FROM ai_note_targets");
      for (const target of targets) {
        await tx.exec("INSERT INTO ai_note_targets(target_key, target_json) VALUES (?, ?)", [destinationKey(target), JSON.stringify(target)]);
      }
    });
  }
  async enqueue(article: Article, targets: Destination[], now: number): Promise<void> {
    await inWriteTransaction(this.db, async (tx) => {
      for (const target of targets) {
        await tx.exec(`INSERT INTO ai_note_publications(article_id, target_key, article_json, target_json, status, updated_at)
          VALUES (?, ?, ?, ?, 'pending', ?) ON CONFLICT(article_id, target_key) DO NOTHING`,
        [article.page_id, destinationKey(target), JSON.stringify(article), JSON.stringify(target), now]);
      }
    });
  }
  async list(articleId: string): Promise<Publication[]> {
    return (await this.db.query<Row>("SELECT * FROM ai_note_publications WHERE article_id = ? ORDER BY target_key", [articleId])).map(decode);
  }
  async find(articleId: string, targetKey: string): Promise<Publication | null> {
    const row = await queryOne<Row>(this.db, "SELECT * FROM ai_note_publications WHERE article_id = ? AND target_key = ?", [articleId, targetKey]);
    return row ? decode(row) : null;
  }
  async expireSending(before: number, now: number): Promise<void> {
    await this.db.exec(`UPDATE ai_note_publications SET status = 'unknown', error_code = 'interrupted_delivery', updated_at = ?
      WHERE status = 'sending' AND updated_at < ?`, [now, before]);
  }
  async claim(articleId: string, targetKey: string, from: "pending" | "failed", attemptId: string, now: number): Promise<boolean> {
    return (await this.db.exec(`UPDATE ai_note_publications SET status = 'sending', attempt_id = ?, error_code = NULL, updated_at = ?
      WHERE article_id = ? AND target_key = ? AND status = ?`, [attemptId, now, articleId, targetKey, from])).changes === 1;
  }
  async finish(articleId: string, targetKey: string, attemptId: string, result: SendResult, now: number): Promise<void> {
    await this.db.exec(`UPDATE ai_note_publications SET status = ?, receipt_json = ?, error_code = ?, updated_at = ?
      WHERE article_id = ? AND target_key = ? AND attempt_id = ? AND status = 'sending'`, [result.status, result.status === "sent" ? JSON.stringify(result.receipt) : null,
      result.status === "sent" ? null : result.error_code, now, articleId, targetKey, attemptId]);
  }
  async reconcile(row: Publication, receipt: Receipt, now: number): Promise<boolean> {
    return (await this.db.exec(`UPDATE ai_note_publications SET status = 'sent', receipt_json = ?, error_code = NULL,
      resolution = 'verified_remote_message', updated_at = ? WHERE article_id = ? AND target_key = ? AND status = 'unknown' AND attempt_id IS NOT DISTINCT FROM ?`, [JSON.stringify(receipt), now, row.article_id, row.target_key, row.attempt_id])).changes === 1;
  }
  async confirmAbsent(row: Publication, reason: string, now: number): Promise<boolean> {
    return (await this.db.exec(`UPDATE ai_note_publications SET status = 'failed', error_code = 'human_confirmed_absent', resolution = ?, updated_at = ?
      WHERE article_id = ? AND target_key = ? AND status = 'unknown' AND attempt_id IS NOT DISTINCT FROM ?`, [reason, now, row.article_id, row.target_key, row.attempt_id])).changes === 1;
  }
}
