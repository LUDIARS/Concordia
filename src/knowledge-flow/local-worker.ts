import Database from "better-sqlite3";
import { WAL_JOURNAL_SIZE_LIMIT_BYTES } from "../db/index.js";
import { initializeLedger } from "./article-ledger.js";
import { advanceArticle, type WorkerSettings } from "./article-worker.js";
import { reviewServer } from "./review-server.js";
import { concordiaBaseUrl, memoriaBaseUrl } from "../config/service-urls.js";
import { publishApprovedArticle } from "./memoria-publication.js";
import { describeWorkerFailure } from "./worker-failure.js";
import { setTimeout as wait } from "node:timers/promises";
function required(name: string): string { const v = process.env[name]?.trim(); if (!v)
    throw new Error("Missing " + name); return v; }
// 取得・検索・評価は Cc の委託が行うので、 ワーカーが持つ設定は DB と記事の保存先だけ (KF-8)。
const cfg: WorkerSettings = { ccUrl: concordiaBaseUrl(), articleDir: required("CC_KNOWLEDGE_ARTICLE_DIR") };
const db = new Database(required("CC_KNOWLEDGE_DB"), { fileMustExist: true });
db.pragma("busy_timeout=5000");
// 本体の DB を直接開くので、 本体の接続と同じく消した行をゼロ埋めし、 WAL を上限で切り詰める
// (spec/data/log-retention.md §6.2)。 口 (DbPort) への載せ替えは C-7 (spec/design/db-port.md §12.6)。
db.pragma("secure_delete = ON");
db.pragma(`journal_size_limit = ${WAL_JOURNAL_SIZE_LIMIT_BYTES}`);
const server = reviewServer(db);
let stopped = false;
process.once("SIGINT", () => { stopped = true; });
process.once("SIGTERM", () => { stopped = true; });
try {
    if (!db.prepare("SELECT 1 FROM sqlite_master WHERE name='knowledge_flow_articles'").get())
        throw new Error("Configure Slack reception first");
    initializeLedger(db);
    await new Promise<void>((resolve, reject) => { server.once("error", reject); server.listen(8787, "127.0.0.1", resolve); });
    while (!stopped) {
        try {
            await advanceArticle(db, cfg);
        }
        catch (e) {
            process.stderr.write(describeWorkerFailure("Knowledge flow worker", e));
        }
        if (!stopped)
            await publishApprovedArticle(db, memoriaBaseUrl()).catch(error => {
                process.stderr.write(describeWorkerFailure("Memoria publication", error));
            });
        if (!stopped)
            await wait(2000);
    }
}
finally {
    if (server.listening)
        await new Promise<void>(resolve => server.close(() => resolve()));
    db.close();
}
