// 作業の一覧の画面の口 (計画の決定 71) の期待値を TS 版で書き出す。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/work_repos.mjs > native/parity/fixtures/work_repos.json
// 動かすのは TS 版そのもの: src/api/work.ts の GET /repos (src/work/{repo-list-cache,repo-scan}.ts と、TS 版の移行を当てた DB)。
// C++ 版は枝を集めず、Nexus の報告から作る。照らすのは応答の鍵・並び・セッションの行。そのために、プロジェクト 1 つを本物の git のリポジトリ 1 つに
// (最後のコミットの時刻 = 作業の最後の時刻)、作業 1 つをセッション 1 本に対応させる。
import { execFileSync } from "node:child_process";
import { mkdirSync, mkdtempSync, rmSync } from "node:fs";
import { register } from "node:module";
import { tmpdir } from "node:os";
import { join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.CONCORDIA_WORK_REPOS_CACHE_INITIAL_WAIT_MS = "20000";
process.env.CONCORDIA_WORK_REPOS_CACHE_REFRESH_DELAY_MS = "0";
process.env.CONCORDIA_REPO_SCAN_GIT_TIMEOUT_MS = "15000";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { workRouter } = await load("api/work.ts");
const { SessionsRepo } = await load("db/sessions-repo.ts");

const NOW = Date.parse("2026-12-24T01:30:00.000Z");
const iso = (minutesAgo) => new Date(NOW - minutesAgo * 60_000).toISOString();
// received は報告を受けた時刻 (何分前か)。15 分を過ぎた物は TS 版の lost
const work = (workId, projectKey, title, state, minutesAgo, received = 1) => ({ received: NOW - received * 60_000, item: { workId, runId: `run-${workId}`, revision: 1, projectKey, title, state, updatedAt: iso(minutesAgo) } });
const works = [
  work("w-1", "Concordia", "受け口の追加", "active", 30), work("w-2", "Concordia", "テストの追加", "waiting", 25),
  work("w-3", "Actio", "一覧の直し", "blocked", 5), work("w-4", "Actio", "前の作業", "done", 9),
  work("w-5", "beta", "途絶えた作業", "active", 40, 40), work("w-6", "Alpha", "やめた作業", "stopped", 40),
];
const status = (w) => (["done", "stopped"].includes(w.item.state) ? "ended" : NOW - w.received > 15 * 60_000 ? "lost" : w.item.state === "blocked" ? "blocked" : "active");
const root = mkdtempSync(join(tmpdir(), "cc-parity-work-"));
try {
  const { db, raw } = await openTsDb(load);
  const insert = raw.prepare("INSERT INTO sessions (id, provider, repo_path, host, started_at, status, last_seen_at, current_task) VALUES (?, 'claude-code', ?, 'pc', 1, ?, ?, ?)");
  for (const project of new Set(works.map((w) => w.item.projectKey))) {
    const path = join(root, project);
    mkdirSync(path);
    const at = works.filter((w) => w.item.projectKey === project).map((w) => w.item.updatedAt).sort().at(-1);
    const git = (...args) => execFileSync("git", ["-C", path, "-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "commit.gpgsign=false", ...args], { env: { ...process.env, GIT_COMMITTER_DATE: at, GIT_AUTHOR_DATE: at } });
    git("init", "-q", "-b", "main");
    git("commit", "-q", "--allow-empty", "-m", "x");
  }
  // listSessions の並び (最後に見た時刻の新しい順) に合わせる
  for (const w of works) insert.run(w.item.runId, join(root, w.item.projectKey), status(w), Math.floor(Date.parse(w.item.updatedAt) / 1000), w.item.title);
  const router = workRouter({ sessions: new SessionsRepo(db), transcriptLogs: {}, resolveWorkspaceRoots: () => [root] });
  const { status: code, body } = await callRoute(router, "GET", "/repos", undefined);
  const parsed = JSON.parse(body);
  // 場所は実行ごとに変わり、C++ 版は持たない
  parsed.root = "";
  parsed.roots = [];
  for (const repo of parsed.repos) {
    delete repo.path;
    delete repo.worktrees;
    delete repo.branch;
  }
  process.stdout.write(`${JSON.stringify({ now: NOW, works, status: code, body: { ...parsed, cache: Object.keys(parsed.cache) } }, null, 1)}\n`);
} finally {
  rmSync(root, { recursive: true, force: true });
}
