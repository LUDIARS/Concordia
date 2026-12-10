import type { DbPort, DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import { createsFirstUseTables, execStatements } from "../db/port/lazy-schema.js";
import { columnNames } from "../db/port/schema-introspection.js";
import { initializeArticleReceipts } from "./slack-receipt.js";
import { randomUUID } from "node:crypto";
import { initializeThreadMaterials, queueThreadMaterials } from "./thread-materials.js";
import type { Report } from "./article-analysis.js";
export type { Report };
/** 取得・分析の失敗をこの回数まで数えたら保留にする (Actio task を blocked にする)。 */
export const MAX_ATTEMPTS = 4;
export interface Article {
    id: number;
    url: string;
    state: string;
}
export async function initializeLedger(db: DbQueryable): Promise<void> {
    await initializeArticleReceipts(db);
    await initializeThreadMaterials(db);
    // 表の正本は migration 181 (SQLite) と Postgres の baseline。 ここで作るのは SQLite だけ (spec/design/db-port.md §15.7)。
    if (createsFirstUseTables(db)) await createLedgerTables(db);
    // 処理の進み具合 (分析中・保留) の正本は Actio task。 記事の状態は open / review / done だけにする。
    await db.exec("UPDATE knowledge_flow_articles SET state='open' WHERE state IN ('analyzing','blocked')");
}
async function createLedgerTables(db: DbQueryable): Promise<void> {
    await execStatements(db, [`CREATE TABLE IF NOT EXISTS knowledge_flow_jobs (
    article_id INTEGER PRIMARY KEY, request_id TEXT NOT NULL UNIQUE, task_ref TEXT, repo TEXT, attempts INTEGER DEFAULT 0,
    body_hash TEXT, page TEXT, report TEXT, error TEXT, sync_status TEXT, retry_after INTEGER DEFAULT 0)`,
    "CREATE INDEX IF NOT EXISTS knowledge_flow_hash ON knowledge_flow_jobs(body_hash)",
    `CREATE TABLE IF NOT EXISTS knowledge_flow_decisions (
      id INTEGER PRIMARY KEY, article_id INTEGER NOT NULL, action TEXT NOT NULL, document TEXT NOT NULL, actor TEXT NOT NULL,
      decided_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)`,
    `CREATE TABLE IF NOT EXISTS knowledge_flow_documents (
      article_id INTEGER NOT NULL, kind TEXT NOT NULL, markdown TEXT NOT NULL, PRIMARY KEY(article_id,kind))`,
    ]);
    // 再分析で進む世代。 委託の同一キーと保存先に入れ、 前の世代の結果を使わないようにする (KF-8)。
    if (!(await columnNames(db, "knowledge_flow_jobs")).has("generation")) await db.exec("ALTER TABLE knowledge_flow_jobs ADD COLUMN generation INTEGER NOT NULL DEFAULT 0");
}
export async function seedJobs(db: DbPort): Promise<void> {
    await db.transaction(async (tx) => {
        const rows = await tx.query<{ id: number }>("SELECT id FROM knowledge_flow_articles WHERE id NOT IN (SELECT article_id FROM knowledge_flow_jobs)");
        for (const row of rows)
            await tx.exec("INSERT INTO knowledge_flow_jobs(article_id,request_id) VALUES (?,?)", [row.id, randomUUID()]);
        const duplicates = await tx.query<{
            id: number;
            article_id: number;
            channel: string;
            thread_ts: string;
        }>("SELECT rowid AS id,* FROM knowledge_flow_receipts WHERE duplicate=1 AND ('duplicate-'||rowid) NOT IN (SELECT id FROM knowledge_flow_notifications)");
        for (const item of duplicates)
            await tx.exec("INSERT INTO knowledge_flow_notifications(id,channel,thread,text) VALUES (?,?,?,?)", ["duplicate-" + item.id, item.channel, item.thread_ts, "重複 · 記事 #" + item.article_id]);
    }, { mode: "write" });
}
/** 記事の受付のスレッドへ返す通知を積む (呼ぶ側のトランザクションの中で)。 */
export async function notifyArticle(db: DbQueryable, id: number, body: string): Promise<void> {
    const target = (await queryOne<{
        channel: string;
        thread_ts: string;
    }>(db, "SELECT channel,thread_ts FROM knowledge_flow_receipts WHERE article_id=? AND duplicate=0 LIMIT 1", [id]))!;
    const chars = Array.from(body);
    const chunkSize = target.channel.startsWith("discord:") ? 1000 : 3000;
    for (let n = 0; n < chars.length; n += chunkSize)
        await db.exec("INSERT INTO knowledge_flow_notifications(id,channel,thread,text) VALUES (?,?,?,?)", [randomUUID(), target.channel, target.thread_ts, chars.slice(n, n + chunkSize).join("")]);
}
export function renderReport(id: number, title: string, report: Report) {
    const e = report.evaluation;
    return [`# ${title}（記事 #${id}）`, e.verdict + " · " + e.category + " · " + e.tags.join(" / "), e.summary,
        "目的（推定） " + e.intent, "対象読者 " + e.audience, "難易度 " + e.difficulty, "再現条件 " + e.conditions,
        "既存知見 " + e.comparison, "反例 " + e.counterexamples, "判定理由 " + e.rationale,
        ...(e.breakEven == null ? [] : ["平均便益がゼロになる反例の割合 " + (e.breakEven * 100).toFixed(1) + "%"]),
        "効果 " + e.effect, ...e.measurements.map(m => `${m.condition} · ${m.control} → ${m.intervention} ${m.unit}（便益 ${m.benefit} ${m.unit}） ${m.url}`),
        ...e.claims.map(c => `${c.statement}\n原文「${c.articleQuote}」 出典「${c.sourceQuote}」 ${c.sourceUrl}`),
        ...(e.steps.length ? [e.verdict === "採用候補" ? "適用手順（採用前）" : "未採用・検証用", ...e.steps.map((s, i) => `${i + 1}. ${s.statement}\n原文「${s.articleQuote}」 出典「${s.sourceQuote}」 ${s.sourceUrl}`)] : []),
        ...report.unavailable.map(url => "取得不能 " + url)].join("\n");
}
/** 失敗が上限に達して止めている記事か。 ワーカーの判断なので Actio の状態からは読まない。 */
export function isHeld(row: { state: string; attempts: number | null }): boolean {
    return row.state === "open" && (row.attempts ?? 0) >= MAX_ATTEMPTS;
}
export async function decide(db: DbPort, id: number, action: string): Promise<void> {
    await db.transaction(async (tx) => {
        const row = await queryOne<{
            state: string;
            report: string | null;
            page: string | null;
            attempts: number;
        }>(tx, `SELECT a.state,j.report,j.page,j.attempts FROM knowledge_flow_articles a JOIN knowledge_flow_jobs j ON a.id=j.article_id WHERE a.id=?`, [id]);
        if (!row || !(row.state === "review" || isHeld(row)))
            throw new Error("現在の状態では操作できません");
        if (action === "retry") {
            // 再分析は世代を進め、 本文の取得からやり直す (前の世代の保存先と委託は使わない)。
            await tx.exec("UPDATE knowledge_flow_jobs SET attempts=0,error=NULL,retry_after=0,sync_status='pending',report=NULL,generation=generation+1 WHERE article_id=?", [id]);
            await tx.exec("UPDATE knowledge_flow_articles SET state='open' WHERE id=?", [id]);
            return;
        }
        if (row.state !== "review" || !row.report || !row.page || !["adopt", "skill", "skip"].includes(action))
            throw new Error("操作できません");
        const report = JSON.parse(row.report) as Report;
        if (action !== "skip" && (report.evaluation.verdict !== "採用候補" || (action === "skill" && !report.evaluation.technical)))
            throw new Error("採用条件を満たしていません");
        const page = JSON.parse(row.page) as {
            title: string;
            url: string;
        };
        const document = renderReport(id, page.title, report) + "\n原記事 " + page.url;
        if (action !== "skip") {
            const put = (kind: string, markdown: string) => tx.exec("INSERT INTO knowledge_flow_documents(article_id,kind,markdown) VALUES (?,?,?)", [id, kind, markdown]);
            await put("knowledge", document);
            if (report.evaluation.technical) {
                const procedure = ["# " + page.title, report.evaluation.conditions, ...report.evaluation.steps.map((s, i) => (i + 1) + ". " + s.statement + "\n   出典 " + s.sourceUrl), "原記事 " + page.url].join("\n\n");
                await put("procedure", procedure);
                if (action === "skill")
                    await put("skill", "---\nname: article-" + id + "\ndescription: " + JSON.stringify(report.evaluation.summary) + "\n---\n\n" + procedure);
            }
        }
        if (action !== "skip") await queueThreadMaterials(tx,id,page.title,page.url,report.evaluation,action==="skill");
        await tx.exec("INSERT INTO knowledge_flow_decisions(article_id,action,document,actor) VALUES (?,?,?,'本社PCのローカル利用者')", [id, action, document]);
        await tx.exec("UPDATE knowledge_flow_jobs SET sync_status='done' WHERE article_id=?", [id]);
        await tx.exec("UPDATE knowledge_flow_articles SET state='done' WHERE id=?", [id]);
        await notifyArticle(tx, id, `記事 #${id} · ${action === "skip" ? "見送り" : action === "skill" ? "ナレッジ・手順書・AIスキル採用" : "採用"}`);
    }, { mode: "write" });
}
