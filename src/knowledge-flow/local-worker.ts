import { openExistingConcordiaDbPort } from "../db/index.js";
import { adoptProcessCredentials } from "../db/process-credentials.js";
import { hasTable } from "../db/port/schema-introspection.js";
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
// DB の資格情報を env から外して預かる (このプロセスは KVS を使わない。 src/db/credential-distribution.ts)。
adoptProcessCredentials(process.env);
// 本体の DB を口で開く (migration は当てない。 SQLite なら消した行のゼロ埋めと WAL の上限は本体の接続と同じ。
// env で Postgres を選んでいれば Postgres を開く)。
const db = await openExistingConcordiaDbPort(required("CC_KNOWLEDGE_DB"));
const server = reviewServer(db);
let stopped = false;
process.once("SIGINT", () => { stopped = true; });
process.once("SIGTERM", () => { stopped = true; });
try {
    if (!await hasTable(db, "knowledge_flow_articles"))
        throw new Error("Configure Slack reception first");
    await initializeLedger(db);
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
    await db.close();
}
