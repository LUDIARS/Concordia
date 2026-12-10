/**
 * ナレッジフローのワーカー (spec/feature/slack-knowledge-flow.md KF-8)。
 *
 * 実行は Cc に任せ、 ワーカーは処理の判断だけを行う。
 * - Cc がやること: 記事の Actio task の作成と状態、 委託 (本文取得・裏付け検索・評価) の起動と状態、 モデルの選択
 * - ワーカーが判断すること: 次に進める段階、 委託の結果の受け入れ (引用の照合)、 本文の重複、
 *   比較する過去の採用記事、 失敗の数え方と保留
 * 処理の進み具合の正本は Actio task、 委託の実行状況の正本は Cc の run、 結果の正本は保存先のファイル。
 * ワーカーの表にはそれらを写さず、 記事の判断 (review / done) と失敗の回数だけを持つ。
 */

import { dialectOf } from "../db/port/dialect.js";
import type { DbPort, DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import { mkdir, writeFile } from "node:fs/promises";
import { isAbsolute } from "node:path";
import { z } from "zod";
import { verifyEvaluation, type Page, type Report } from "./article-analysis.js";
import { articleDir, evaluationInputPath, evaluationStage, fetchStage, researchStage, RESEARCH_DIRECTIONS, type ArticleScope } from "./article-stages.js";
import { MAX_ATTEMPTS, notifyArticle, renderReport, seedJobs, type Article } from "./article-ledger.js";
import { advanceStage, type CcRequest } from "./stage-delegation.js";

export interface WorkerSettings {
    /** この拠点の Cc ローカル API。 */
    ccUrl: string;
    /** 委託の入出力を置く記事の保存先 (絶対パス)。 */
    articleDir: string;
}
interface Job extends Article {
    task_ref: string | null;
    attempts: number;
    generation: number;
}
class TaskPaused extends Error {
}
async function cc(cfg: WorkerSettings, path: string, method = "GET", body?: unknown) {
    const url = new URL(path, cfg.ccUrl);
    if (!["127.0.0.1", "localhost", "[::1]"].includes(url.hostname))
        throw new Error("Local Cc URL required");
    const r = await fetch(url, { method, redirect: "error", signal: AbortSignal.timeout(15000), headers: { "Content-Type": "application/json" }, body: body === undefined ? undefined : JSON.stringify(body) })
        .catch(() => { throw new TaskPaused("Cc connection unavailable"); });
    if (!r.ok)
        throw new TaskPaused("Cc HTTP " + r.status);
    return await r.json();
}
/** 記事 task の照会結果。 repo_path は Cc が決める委託の作業ディレクトリ。 */
const taskView = z.object({ reference: z.string().startsWith("actio:"), actio_status: z.string().nullable(), repo_path: z.string().min(1) });
/** Actio task がこの状態のときだけ委託を進める。 */
const RUNNABLE = ["delegated", "in_progress"];

export async function advanceArticle(db: DbPort, cfg: WorkerSettings) {
    if (!isAbsolute(cfg.articleDir))
        throw new Error("Article directory must be an absolute path");
    await seedJobs(db);
    const call: CcRequest = (path, method, body) => cc(cfg, path, method, body);
    // Actio へ送る状態変更の予約。 送れたら消す (状態の写しではなく、 未送信の命令)。
    const sync = await queryOne<{
        article_id: number;
        task_ref: string;
        sync_status: string;
    }>(db, `SELECT article_id,task_ref,sync_status FROM knowledge_flow_jobs WHERE sync_status IS NOT NULL AND task_ref IS NOT NULL AND retry_after<=${dialectOf(db).epochSeconds()} ORDER BY retry_after,article_id LIMIT 1`);
    if (sync) {
        await db.exec(`UPDATE knowledge_flow_jobs SET retry_after=${dialectOf(db).epochSeconds()}+30 WHERE article_id=?`, [sync.article_id]);
        await call("/v1/knowledge-flow/tasks/state", "PATCH", { reference: sync.task_ref, status: sync.sync_status });
        await db.exec("UPDATE knowledge_flow_jobs SET sync_status=NULL WHERE article_id=? AND sync_status=?", [sync.article_id, sync.sync_status]);
    }
    const job = await queryOne<Job>(db, `SELECT a.*,j.task_ref,j.attempts,j.generation FROM knowledge_flow_articles a
    JOIN knowledge_flow_jobs j ON a.id=j.article_id WHERE a.state='open' AND j.sync_status IS NULL AND j.retry_after<=${dialectOf(db).epochSeconds()} ORDER BY j.retry_after,a.id LIMIT 1`);
    if (!job)
        return;
    await db.exec(`UPDATE knowledge_flow_jobs SET retry_after=${dialectOf(db).epochSeconds()}+30 WHERE article_id=?`, [job.id]);
    if (!job.task_ref) {
        const fromDiscord = await queryOne(db, "SELECT 1 FROM knowledge_flow_receipts WHERE article_id=? AND duplicate=0 AND channel LIKE 'discord:%'", [job.id]);
        const created = taskView.parse(await call(`/v1/knowledge-flow/articles/${job.id}/task`, "POST", { url: job.url, source: fromDiscord ? "Discord" : "Slack" }));
        await db.exec("UPDATE knowledge_flow_jobs SET task_ref=? WHERE article_id=?", [created.reference, job.id]);
        job.task_ref = created.reference;
    }
    const task = taskView.parse(await call("/v1/knowledge-flow/tasks/status?" + new URLSearchParams({ reference: job.task_ref })));
    const status = task.actio_status;
    if (job.attempts >= MAX_ATTEMPTS) {
        // 保留中。 人が Actio で task を open に戻したら最初の段階から数え直す。
        if (status === "open")
            await db.exec("UPDATE knowledge_flow_jobs SET attempts=0,error=NULL WHERE article_id=?", [job.id]);
        return;
    }
    if (status === "open")
        await call("/v1/knowledge-flow/tasks/state", "PATCH", { reference: job.task_ref, status: "delegated" });
    else if (!RUNNABLE.includes(status ?? ""))
        return;
    const scope: ArticleScope = { id: job.id, url: job.url, generation: job.generation, attempt: job.attempts, root: cfg.articleDir };
    let stage = "本文の取得（Cc の委託・記事 URL・公開範囲・Notion コネクタの認証を確認）";
    try {
        await mkdir(articleDir(scope), { recursive: true });
        const article = await advanceStage(call, fetchStage(scope), task.repo_path);
        if (!article)
            return;
        const same = await queryOne<{
            article_id: number;
        }>(db, "SELECT article_id FROM knowledge_flow_jobs WHERE body_hash=? AND article_id<>? ORDER BY article_id LIMIT 1", [article.hash, job.id]);
        if (same) {
            await db.transaction(async (tx) => {
                await tx.exec("UPDATE knowledge_flow_articles SET state='done' WHERE id=?", [job.id]);
                await tx.exec("UPDATE knowledge_flow_jobs SET sync_status='done',page=? WHERE article_id=?", [JSON.stringify(article), job.id]);
                await notifyArticle(tx, job.id, "本文重複 · 元の記事 #" + same.article_id);
            }, { mode: "write" });
            return;
        }
        const findings = [];
        for (let direction = 0; direction < RESEARCH_DIRECTIONS.length; direction++) {
            stage = `裏付けの検索「${RESEARCH_DIRECTIONS[direction]}」（Cc の委託・保存形式を確認）`;
            const finding = await advanceStage(call, researchStage(scope, direction), task.repo_path);
            if (!finding)
                return;
            findings.push(finding);
        }
        const evidence = independentSources(article, findings.flatMap(f => f.sources));
        const prior = await priorAdoptions(db, job.id, article);
        stage = "評価（Cc の委託・評価基準・保存形式を確認）";
        await writeEvaluationInput(scope, { article, sources: evidence, unavailable: [], previous: prior.items, research: findings.map(f => f.notes) });
        const evaluation = await advanceStage(call, evaluationStage(scope), task.repo_path);
        if (!evaluation)
            return;
        const report: Report = { evaluation: verifyEvaluation(evaluation, article, evidence), evidence, unavailable: [] };
        await db.transaction(async (tx) => {
            await tx.exec("UPDATE knowledge_flow_jobs SET body_hash=?,page=?,report=?,error=NULL WHERE article_id=?", [article.hash, JSON.stringify(article), JSON.stringify(report), job.id]);
            await tx.exec("UPDATE knowledge_flow_articles SET state='review' WHERE id=?", [job.id]);
            await notifyArticle(tx, job.id, renderReport(job.id, article.title, report) + "\n原記事 " + article.url + `\n過去の採用記事 ${prior.total} 件中 ${prior.items.length} 件を比較`);
        }, { mode: "write" });
    }
    catch (error) {
        if (error instanceof TaskPaused)
            return;
        // 委託の出力やコマンドの引数を残さない。 段階と例外の種類だけを記録する。
        const reason = stage + " · " + (error instanceof Error ? error.name : "Error");
        const held = job.attempts + 1 >= MAX_ATTEMPTS;
        await db.transaction(async (tx) => {
            await tx.exec("UPDATE knowledge_flow_jobs SET attempts=attempts+1,error=?,sync_status=? WHERE article_id=?", [reason, held ? "blocked" : null, job.id]);
            if (held)
                await notifyArticle(tx, job.id, `記事 #${job.id} ${job.url} · ${reason}。委託の結果を確認し、ローカル画面から再分析してください。`);
        }, { mode: "write" });
    }
}

/** 記事と同じ本文・同じ URL の重複を除いた裏付け資料。 */
function independentSources(article: Page, sources: Page[]): Page[] {
    const seen = new Set<string>();
    return sources.filter(source => {
        if (source.hash === article.hash || source.url === article.url || seen.has(source.url))
            return false;
        seen.add(source.url);
        return true;
    });
}

/** 同じチャンネルで採用した記事のうち、 語の重なりが多いものを比較対象にする (8 件まで)。 */
async function priorAdoptions(db: DbQueryable, id: number, article: Page) {
    const related = await db.query<{
        article_id: number;
        document: string;
    }>(`SELECT DISTINCT d.article_id,d.document FROM knowledge_flow_decisions d JOIN knowledge_flow_receipts r ON r.article_id=d.article_id
      JOIN knowledge_flow_receipts current ON current.team=r.team AND current.channel=r.channel AND current.duplicate=0
      WHERE current.article_id=? AND d.action IN ('adopt','skill') ORDER BY d.article_id DESC`, [id]);
    const terms = [...new Set((article.title + " " + article.text.slice(0, 1000)).toLowerCase().match(/[a-z0-9]{2,}|[\p{Script=Han}]{2,5}|[\p{Script=Katakana}]{2,}/gu) ?? [])];
    const ranked = related.map(item => ({ item, score: terms.filter(term => item.document.toLowerCase().includes(term)).length }));
    const items = ranked.filter(hit => hit.score > 0).sort((a, b) => b.score - a.score).slice(0, 8).map(hit => hit.item);
    return { total: related.length, items };
}

/** 評価の委託に渡す入力。 委託の実行中に書き換えないよう、 無いときだけ書く。 */
async function writeEvaluationInput(scope: ArticleScope, input: unknown) {
    await writeFile(evaluationInputPath(scope), JSON.stringify(input, null, 2), { encoding: "utf8", flag: "wx" }).catch((error: NodeJS.ErrnoException) => {
        if (error.code !== "EEXIST")
            throw error;
    });
}
