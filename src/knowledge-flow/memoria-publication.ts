import { dialectOf } from "../db/port/dialect.js";
import type { DbQueryable } from "../db/port/types.js";
import { createsFirstUseTables } from "../db/port/lazy-schema.js";
import { queryOne } from "../db/port/db-port.js";

export async function initializeMemoriaPublication(db: DbQueryable): Promise<void> {
    // 表の正本は migration 181 (SQLite) と Postgres の baseline。 ここで作るのは SQLite だけ (spec/design/db-port.md §15.7)。
    if (!createsFirstUseTables(db)) return;
    await db.exec(`CREATE TABLE IF NOT EXISTS knowledge_flow_memoria_publications (
        article_id INTEGER PRIMARY KEY, publication_key TEXT NOT NULL UNIQUE,
        remote_id INTEGER, next_attempt INTEGER NOT NULL DEFAULT 0)`);
}

// Memoria's local receiver must implement PUT by publication key. A lost
// acknowledgement can then be reconciled without creating a second article.
export async function publishApprovedArticle(db: DbQueryable, base: string, send = fetch): Promise<void> {
    const row = await queryOne<{ article_id: number; publication_key: string; page: string; markdown: string }>(db, `SELECT p.article_id,p.publication_key,j.page,d.markdown
        FROM knowledge_flow_memoria_publications p
        JOIN knowledge_flow_jobs j ON j.article_id=p.article_id
        JOIN knowledge_flow_documents d ON d.article_id=p.article_id AND d.kind='knowledge'
        WHERE p.remote_id IS NULL AND p.next_attempt<=${dialectOf(db).epochSeconds()}
        ORDER BY p.next_attempt,p.article_id LIMIT 1`);
    if (!row) return;
    const endpoint = new URL("/api/ai/articles/imports/" + encodeURIComponent(row.publication_key), base);
    if (endpoint.protocol !== "http:" || !["localhost", "127.0.0.1", "[::1]"].includes(endpoint.hostname))
        throw new Error("Local Memoria URL required");
    const claim = await db.exec(`UPDATE knowledge_flow_memoria_publications SET next_attempt=${dialectOf(db).epochSeconds()}+60
        WHERE article_id=? AND remote_id IS NULL AND next_attempt<=${dialectOf(db).epochSeconds()}`, [row.article_id]);
    if (!claim.changes) return;
    const page = JSON.parse(row.page) as { title: string; url: string };
    const response = await send(endpoint, { method: "PUT", redirect: "error", signal: AbortSignal.timeout(10000),
        headers: { "content-type": "application/json" },
        body: JSON.stringify({ title: page.title, body_md: row.markdown, source_url: page.url }) });
    if (!response.ok) throw new Error("Memoria publication HTTP " + response.status);
    const result = await response.json() as { id?: number };
    if (!Number.isSafeInteger(result.id) || Number(result.id) < 1) throw new Error("Missing Memoria article ID");
    await db.exec("UPDATE knowledge_flow_memoria_publications SET remote_id=? WHERE article_id=?", [Number(result.id), row.article_id]);
}
