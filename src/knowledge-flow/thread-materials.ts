import type { DbQueryable } from "../db/port/types.js";
import { createsFirstUseTables } from "../db/port/lazy-schema.js";
import { queryOne } from "../db/port/db-port.js";
import type { Evaluation } from "./article-analysis.js";
import { initializeMemoriaPublication } from "./memoria-publication.js";
import { randomUUID } from "node:crypto";

export interface ThreadMaterial { name: string; markdown: string }
export async function initializeThreadMaterials(db: DbQueryable): Promise<void> {
  await initializeMemoriaPublication(db);
  // 表の正本は migration 181 (SQLite) と Postgres の baseline。 ここで作るのは SQLite だけ (spec/design/db-port.md §15.7)。
  if (!createsFirstUseTables(db)) return;
  await db.exec(`CREATE TABLE IF NOT EXISTS knowledge_flow_publication_channel (
    singleton INTEGER PRIMARY KEY CHECK(singleton=1), guild TEXT NOT NULL, channel TEXT NOT NULL)`);
  await db.exec(`CREATE TABLE IF NOT EXISTS knowledge_flow_thread_materials (
    notice TEXT NOT NULL, name TEXT NOT NULL, markdown TEXT NOT NULL, PRIMARY KEY(notice,name))`);
}

export async function configurePublicationChannel(db: DbQueryable, guild: string, channel: string): Promise<void> {
  await initializeThreadMaterials(db);
  await db.exec(`INSERT INTO knowledge_flow_publication_channel(singleton,guild,channel) VALUES (1,?,?)
    ON CONFLICT(singleton) DO UPDATE SET guild=excluded.guild,channel=excluded.channel`, [guild, channel]);
}

// The approval and these immutable delivery snapshots are committed together (call with the approval's tx).
export async function queueThreadMaterials(db: DbQueryable, articleId: number, title: string, url: string, evaluation: Evaluation, skillApproved: boolean): Promise<void> {
  const target = await queryOne<{channel:string;thread_ts:string}>(db, `SELECT r.channel,r.thread_ts FROM knowledge_flow_receipts r
    JOIN knowledge_flow_publication_channel p ON r.channel='discord:'||p.guild||':'||p.channel
    WHERE r.article_id=? ORDER BY r.duplicate,r.rowid LIMIT 1`, [articleId]);
  if (!target) return;
  await db.exec("INSERT INTO knowledge_flow_memoria_publications(article_id,publication_key) VALUES (?,?)", [articleId,randomUUID()]);
  const notice = "approved-materials-" + articleId;
  const memory = ["# "+title, evaluation.summary, "## 適用条件", evaluation.conditions,
    "## 反例", evaluation.counterexamples, "## 根拠", ...evaluation.claims.map(c=>"- "+c.statement+" — "+c.sourceUrl), "原記事 "+url].join("\n\n");
  const insert = "INSERT INTO knowledge_flow_thread_materials(notice,name,markdown) VALUES (?,?,?)";
  await db.exec(insert, [notice,"MEMORY.md",memory]);
  if (skillApproved) {
    const skill = await queryOne<{markdown:string}>(db, "SELECT markdown FROM knowledge_flow_documents WHERE article_id=? AND kind='skill'", [articleId]);
    if (!skill) throw new Error("Approved skill document missing");
    await db.exec(insert, [notice,"SKILL.md",skill.markdown]);
  }
  await db.exec("INSERT INTO knowledge_flow_notifications(id,channel,thread,text) VALUES (?,?,?,?)",
    [notice,target.channel,target.thread_ts,"記事 #"+articleId+" の採用資料 · "+title]);
}
export async function threadMaterials(db: DbQueryable, notice: string): Promise<ThreadMaterial[]> {
  return db.query<ThreadMaterial>("SELECT name,markdown FROM knowledge_flow_thread_materials WHERE notice=? ORDER BY name", [notice]);
}
