import type { DbQueryable } from "../db/port/types.js";
import { createsFirstUseTables } from "../db/port/lazy-schema.js";

export async function initializeNotifications(db: DbQueryable): Promise<void> {
    // 表の正本は migration 181 (SQLite) と Postgres の baseline。 ここで作るのは SQLite だけ (spec/design/db-port.md §15.7)。
    if (!createsFirstUseTables(db)) return;
    await db.exec(`CREATE TABLE IF NOT EXISTS knowledge_flow_notifications (
      id TEXT PRIMARY KEY, channel TEXT NOT NULL, thread TEXT NOT NULL, text TEXT NOT NULL, state TEXT NOT NULL DEFAULT 'pending',
      retry_after INTEGER NOT NULL DEFAULT 0)`);
}

export async function acknowledgeReceipt(db: DbQueryable, receipt: number, article: number, channel: string, thread: string, duplicate: boolean): Promise<void> {
    const id = (duplicate ? "duplicate-" : "receipt-") + receipt;
    const text = duplicate ? "重複 · 記事 #" + article : "記事 #" + article + " を受け付けました。ナレッジとして取り込みます。";
    await db.exec("INSERT INTO knowledge_flow_notifications(id,channel,thread,text) VALUES (?,?,?,?)", [id, channel, thread, text]);
}
