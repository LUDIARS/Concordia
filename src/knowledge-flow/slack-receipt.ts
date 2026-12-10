import type { DbPort, DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import { createsFirstUseTables, lazySchema } from "../db/port/lazy-schema.js";
import { articleSubmission, type ArticleEvent } from "./slack-article.js";
import { acknowledgeReceipt, initializeNotifications } from "./receipt-notification.js";
/** 監視チャンネル (環境設定の scope または登録済みの監視先) か。 該当する投稿はナレッジフローが受け持つ。 */
export function articleChannelOwner(scopes: readonly string[], watches?: (team: string, channel: string) => boolean) {
    const allowed = new Set(scopes);
    return (team: string | undefined, channel: string | undefined): boolean =>
        Boolean(team && channel && (allowed.has(team + "/" + channel) || watches?.(team, channel)));
}

/** 記事と受付の表。 受付 (Slack・Discord) とワーカーが使う。 */
export async function initializeArticleReceipts(db: DbQueryable): Promise<void> {
    await initializeNotifications(db);
    // 表の正本は migration 181 (SQLite) と Postgres の baseline。 ここで作るのは SQLite だけ (spec/design/db-port.md §15.7)。
    if (!createsFirstUseTables(db)) return;
    await db.exec(`CREATE TABLE IF NOT EXISTS knowledge_flow_articles (
      id INTEGER PRIMARY KEY, url TEXT NOT NULL UNIQUE, state TEXT NOT NULL DEFAULT 'open',
      received_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
    )`);
    await db.exec(`CREATE TABLE IF NOT EXISTS knowledge_flow_receipts (
      team TEXT NOT NULL, channel TEXT NOT NULL, event_id TEXT NOT NULL, message_ts TEXT NOT NULL,
      thread_ts TEXT NOT NULL, article_id INTEGER NOT NULL REFERENCES knowledge_flow_articles(id),
      duplicate INTEGER NOT NULL, PRIMARY KEY(team, channel, event_id, article_id)
    )`);
}

export type ArticleInbox = (team: string | undefined, eventId: string | undefined, event: ArticleEvent, bot: string | null,
    options?: { oncePerMessage?: boolean }) => Promise<void>;

// A receipt owns the message-to-article association, independently of worker availability.
export function createArticleInbox(db: DbPort, scopes: readonly string[], watches?: (team: string, channel: string) => boolean): ArticleInbox {
    const owns = articleChannelOwner(scopes, watches);
    const ensure = lazySchema(db, initializeArticleReceipts);
    // 記事・受付・受付の返信は 1 つの書き込みのトランザクションで書く。
    const save = (team: string, channel: string, id: string, event: ArticleEvent, bot: string | null, oncePerMessage: boolean) => db.transaction(async (tx) => {
        const submission = articleSubmission(event, bot);
        if (!submission)
            return;
        for (const url of submission.urls) {
            const result = await tx.exec("INSERT INTO knowledge_flow_articles(url) VALUES (?) ON CONFLICT(url) DO NOTHING", [url]);
            const article = (await queryOne<{ id: number }>(tx, "SELECT id FROM knowledge_flow_articles WHERE url=?", [url]))!;
            // A Discord partial update may not include the previous text.
            // 📚 の受付は同じ投稿の同じ記事を 1 回だけ受け付ける (KF-9)。
            if ((oncePerMessage || event.subtype === "message_changed") && await queryOne(tx, "SELECT 1 FROM knowledge_flow_receipts WHERE team=? AND channel=? AND message_ts=? AND article_id=?", [team, channel, submission.ts, article.id])) continue;
            const receipt = await queryOne<{ seq: number }>(tx, `INSERT INTO knowledge_flow_receipts(team,channel,event_id,message_ts,thread_ts,article_id,duplicate)
        VALUES (?,?,?,?,?,?,?) ON CONFLICT DO NOTHING RETURNING rowid AS seq`, [team, channel, id, submission.ts, submission.thread, article.id, Number(!result.changes)]);
            if (receipt) await acknowledgeReceipt(tx, receipt.seq, article.id, channel, submission.thread, !result.changes);
        }
    }, { mode: "write" });
    return async (team, eventId, event, bot, options = {}) => {
        if (!team || !event.channel || !owns(team, event.channel))
            return;
        if (!eventId)
            throw new Error("Missing Slack event identity");
        await ensure();
        await save(team, event.channel, eventId, event, bot, options.oncePerMessage === true);
    };
}
