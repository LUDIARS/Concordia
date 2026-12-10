import { dialectOf } from "../db/port/dialect.js";
import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
export function startThreadDelivery(db: DbQueryable, send: (channel: string, thread: string, text: string, id: string) => Promise<void>, warn: (message: string) => void, discordGuild?: string) {
    let active: Promise<void> | undefined;
    async function deliver() {
        const route = discordGuild ? "channel LIKE ?" : "channel NOT LIKE ?";
        const prefix = discordGuild ? "discord:" + discordGuild + ":%" : "discord:%";
        const row = await queryOne<{
            id: string;
            channel: string;
            thread: string;
            text: string;
        }>(db, `SELECT * FROM knowledge_flow_notifications WHERE state='pending' AND retry_after<=${dialectOf(db).epochSeconds()} AND `+route+" ORDER BY rowid LIMIT 1", [prefix]);
        if (!row)
            return;
        if (!(await db.exec("UPDATE knowledge_flow_notifications SET state='sending' WHERE id=? AND state='pending'", [row.id])).changes)
            return;
        try {
            await send(row.channel, row.thread, row.text, row.id);
        }
        catch (error) {
            const code = (error as {
                data?: {
                    error?: string;
                };
            }).data?.error;
            const discordError = discordGuild ? (error as {status?:number}).status : undefined;
            const state = discordError === 429 ? "pending"
                : discordError && discordError >= 400 && discordError < 500 ? "failed"
                : code && ["channel_not_found", "not_in_channel", "missing_scope", "is_archived"].includes(code) ? "failed" : code ? "pending" : "unknown";
            await db.exec(`UPDATE knowledge_flow_notifications SET state=?,retry_after=${dialectOf(db).epochSeconds()}+60 WHERE id=?`, [state, row.id]);
            return;
        }
        await db.exec("UPDATE knowledge_flow_notifications SET state='sent' WHERE id=?", [row.id]);
    }
    // 走っている間は次の回を飛ばす。
    const timer = setInterval(() => {
        if (!active)
            active = deliver().catch(e => warn(String(e))).finally(() => { active = undefined; });
    }, 2000);
    timer.unref();
    return async () => { clearInterval(timer); await active; };
}
