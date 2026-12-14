// P7d の突き合わせの期待値を TS 版で書き出す (計画の §3、決定 40)。
//   node --experimental-transform-types --no-warnings native/parity/tools/prs.mjs > native/parity/fixtures/prs.json
// パッケージは入れない。hono・zod・discord.js などは ts-loader.mjs の代わりで通し、DB は node:sqlite に TS 版の移行を全部当てる。
// 動かすのは TS 版そのもの: pr_records の読み書き (PrRecordsRepo)・キューの組み立てと Markdown・gh の全体の取り込みと状態の同期
// (偽の gh を PATH の先頭に置いて argv を記録する)・Revisor の一覧の読み取り (偽の fetch と偽の Excubitor)・重ね合わせ・
// Revisor local PR の一覧の Markdown・Revisor の設定の状態・口 (/v1/prs・/v1/admin/revisor/config の GET)・
// Discord の /prs と /rv-prs・Slack の /concordia prs・PR キューのチャンネルの投稿。
// 時刻は Date.now を差し替えて決める (C++ 版のテストも同じ時刻を渡す)。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";
import { chmodSync, mkdtempSync, readFileSync, rmSync, writeFileSync, existsSync } from "node:fs";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
register("./ts-loader.mjs", import.meta.url);

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

let NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
const realNow = Date.now;
Date.now = () => NOW_MS;
const setNowSec = (sec) => { NOW_MS = sec * 1000; };

const schema = await load("db/schema.ts");
const { PrRecordsRepo } = await load("db/pr-records-repo.ts");
const { buildPrQueue, bucketOf } = await load("pr/queue.ts");
const { renderPrQueueMarkdown } = await load("pr/render.ts");
const { isOwnerRepo, normalizeRepoOrigin, prUrlFor } = await load("pr/normalize.ts");
const { parseSearchPrs, startPrFullSync } = await load("pr/full-sync.ts");
const { startPrReconciler } = await load("pr/reconcile.ts");
const { RevisorClient } = await load("pr/revisor-client.ts");
const { overlayOpenDetails } = await load("pr/revisor-listing-overlay.ts");
const { renderRevisorLocalPrListMarkdown, buildRevisorLocalPrDigest, REVISOR_PR_GUIDANCE } = await load("pr/local-pr-listing.ts");
const { revisorConfigStatus, resolveRevisorWorkflowToken } = await load("pr/revisor-config.ts");
const { isRevisorHealth, RevisorEndpointResolver } = await load("pr/revisor-endpoint.ts");
const { SecretBox, resolveSecretKey } = await load("shared/secret-box.ts");
const { prsRouter } = await load("api/prs.ts");
const { revisorAdminRouter } = await load("api/revisor-admin.ts");
const prsCommand = (await load("discord/commands/prs.ts")).default;
const rvPrsCommand = (await load("discord/commands/rv-prs.ts")).default;
const { runSlackSlash } = await load("slack/slash.ts");
const { upsertPrQueueChannelMessage } = await load("discord/pr-queue-channel.ts");
const { makeChatReadModel } = await load("api/chat-read-models.ts");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));

// ---- DB の口 (node:sqlite に TS 版の移行を全部当てる) ----
function betterSqlite(raw) {
  return {
    prepare: (sql) => {
      const stmt = raw.prepare(sql);
      return { all: (...p) => stmt.all(...p), get: (...p) => stmt.get(...p), run: (...p) => stmt.run(...p) };
    },
    exec: (sql) => raw.exec(sql),
    pragma: (text) => raw.exec(`PRAGMA ${text}`),
    transaction: (fn) => {
      const run = (begin) => (...args) => {
        raw.exec(begin);
        try { const r = fn(...args); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
      };
      const tx = run("BEGIN");
      tx.immediate = run("BEGIN IMMEDIATE");
      tx.deferred = run("BEGIN DEFERRED");
      tx.exclusive = run("BEGIN EXCLUSIVE");
      return tx;
    },
  };
}
function dbPort(raw) {
  const queryable = (mode) => ({
    kind: "sqlite", mode,
    query: async (sql, params = []) => raw.prepare(sql).all(...params).map((row) => ({ ...row })),
    exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
  });
  return {
    ...queryable(undefined),
    closed: false,
    close: async () => undefined,
    transaction: async (run, options) => {
      raw.exec(options?.mode === "write" ? "BEGIN IMMEDIATE" : "BEGIN");
      try { const r = await run(queryable(options?.mode ?? "read")); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
    },
  };
}
function freshDb() {
  const raw = new DatabaseSync(":memory:");
  schema.applyMigrations(betterSqlite(raw));
  return raw;
}
const schemaDb = freshDb();
out.schema = {
  pr_records: {
    sql: schemaDb.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = 'pr_records'").get().sql,
    columns: schemaDb.prepare("PRAGMA table_info(pr_records)").all().map((c) => ({ ...c })),
    indexes: schemaDb.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = 'pr_records' AND sql IS NOT NULL ORDER BY name").all().map((r) => ({ ...r })),
  },
  revisor_config: {
    sql: schemaDb.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = 'revisor_config'").get().sql,
    columns: schemaDb.prepare("PRAGMA table_info(revisor_config)").all().map((c) => ({ ...c })),
  },
};

// ---- 正規化 ----
const origins = [
  "LUDIARS/Concordia", " LUDIARS/Concordia ", "https://github.com/LUDIARS/Concordia", "https://github.com/LUDIARS/Concordia.git",
  "https://github.com/LUDIARS/Concordia/", "http://example.com/o/r.git/", "git@github.com:LUDIARS/Revisor.git", "git@github.com:o/r",
  "C:/path/to/Repo", "E:\\Document\\Ars\\Concordia", "", "   ", "owner/repo/extra", "o/r.git", "own er/repo", "ö/r", "a_b.c-d/e.f_g",
  "https://github.com/o", "ssh://git@github.com/o/r.git", "../x", "./.", "x/..",
];
out.normalize = origins.map((input) => ({
  input, is_owner_repo: isOwnerRepo(input), normalized: normalizeRepoOrigin(input), url: prUrlFor(input, 7),
}));

// ---- pr_records の読み書き (台本) ----
{
  const raw = freshDb();
  const repo = new PrRecordsRepo(dbPort(raw));
  const steps = [];
  const step = async (now, op, args, fn) => {
    setNowSec(now);
    try { steps.push({ now, op, args, result: plain(await fn()) }); } catch (e) { steps.push({ now, op, args, error: errorOf(e) }); }
  };
  const upsert = (now, input) => step(now, "upsertFromStat", input, () => repo.upsertFromStat(input));
  const reconcile = (now, input) => step(now, "reconcile", input, () => repo.reconcile(input));
  const list = (now, opts) => step(now, "list", opts, () => repo.list(opts));
  await upsert(1000, { repo_origin: "LUDIARS/Concordia", number: 1, title: "First", url: "https://github.com/LUDIARS/Concordia/pull/1", head_branch: "feat/a", author_session_id: "s1" });
  await upsert(1001, { repo_origin: "LUDIARS/Concordia", number: 1, title: "", url: null, author_session_id: "s2", persona_name: "P", base_branch: "main", repo_path: "E:/x" });
  await upsert(1002, { repo_origin: "LUDIARS/Revisor", number: 5, title: "R5" });
  await upsert(1003, { repo_origin: "LUDIARS/Concordia", number: 2, title: "Second", base_branch: "develop", head_sha: "abc" });
  await upsert(1004, { repo_origin: "o/r", number: 9 });
  await step(1005, "findByKey", ["LUDIARS/Concordia", 1], () => repo.findByKey("LUDIARS/Concordia", 1));
  await step(1005, "findByKey", ["LUDIARS/Concordia", 99], () => repo.findByKey("LUDIARS/Concordia", 99));
  await reconcile(1006, { repo_origin: "LUDIARS/Concordia", number: 1, title: "", state: "merged", ci_status: "success", review_state: "approved", merged_at: 900, closed_at: 901 });
  await reconcile(1007, { repo_origin: "nobody/none", number: 1, state: "closed" });
  await reconcile(1008, { repo_origin: "LUDIARS/Concordia", number: 2, ci_status: "pending", additions: 3, deletions: null, url: null, head_sha: null });
  await reconcile(1009, { repo_origin: "LUDIARS/Revisor", number: 5 });
  await reconcile(1010, { repo_origin: "LUDIARS/Revisor", number: 5, title: "R5 renamed", review_state: "changes_requested", state: "draft" });
  await upsert(1011, { repo_origin: "LUDIARS/Concordia", number: 1, title: "Back to open?" });
  await reconcile(1012, { repo_origin: "o/r", number: 9, state: "closed", closed_at: 1012 });
  await upsert(1013, { repo_origin: "a/b", number: 3, title: "ab", author_session_id: "s1" });
  await reconcile(1014, { repo_origin: "a/b", number: 3, state: "merged", merged_at: null });
  await step(1015, "listActive", null, () => repo.listActive());
  await step(1015, "listRecentlyMerged", 10, () => repo.listRecentlyMerged(10));
  await step(1015, "listRecentlyMerged", 1, () => repo.listRecentlyMerged(1));
  await list(1015, {});
  await list(1015, { states: ["open"] });
  await list(1015, { states: ["open", "draft"] });
  await list(1015, { states: ["merged", "closed"] });
  await list(1015, { repo_origin: "LUDIARS/Concordia" });
  await list(1015, { author_session_id: "s1" });
  await list(1015, { limit: 1 });
  await list(1015, { limit: 0 });
  await list(1015, { limit: 9999, states: [] });
  await list(1015, { states: ["open"], repo_origin: "LUDIARS/Concordia", author_session_id: "s1", limit: 5 });
  await step(1015, "distinctActiveOrigins", null, () => repo.distinctActiveOrigins());
  out.records = steps;
}

// ---- キューと Markdown ----
const rowSeeds = [
  // [repo, number, title, review, ci, state, updated, author, url, merged_at]
  ["LUDIARS/Concordia", 10, "承認済みの変更", "approved", "success", "open", 2000, "s-a", "https://github.com/LUDIARS/Concordia/pull/10", null],
  ["LUDIARS/Concordia", 11, "CI が落ちた承認済み", "approved", "failure", "open", 1500, null, null, null],
  ["LUDIARS/Revisor", 3, "レビュー待ち", "needs_review", "unknown", "open", 2100, "s-b", "https://github.com/LUDIARS/Revisor/pull/3", null],
  ["LUDIARS/Revisor", 4, "", "none", "pending", "draft", 1900, null, null, null],
  ["o/r", 1, "進行中 (変更要求)", "changes_requested", "failure", "open", 1800, "s-c", "https://github.com/o/r/pull/1", null],
  ["o/r", 2, "進行中 (レビュー中) `code` <tag> @everyone " + "長".repeat(90), "reviewing", "success", "open", 2200, null, null, null],
  ["o/r", 3, "マージ済み 1", "approved", "success", "merged", 1000, "s-a", "https://github.com/o/r/pull/3", 1700],
  ["o/r", 4, "マージ済み 2", "approved", "success", "merged", 1100, null, null, null],
  ["o/r", 5, "閉じた", "none", "unknown", "closed", 1200, null, null, null],
  ["LUDIARS/Actio", 7, "もう一つのレビュー待ち", "needs_review", "failure", "open", 1700, "s-b", null, null],
];
async function seededRepo(seeds) {
  const raw = freshDb();
  for (const [repoOrigin, number, title, review, ci, state, updated, author, url, mergedAt] of seeds) {
    raw.prepare(`INSERT INTO pr_records (repo_origin, number, title, url, state, ci_status, review_state, author_session_id, created_at, updated_at, merged_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`).run(repoOrigin, number, title, url, state, ci, review, author, updated - 100, updated, mergedAt);
  }
  return { raw, repo: new PrRecordsRepo(dbPort(raw)) };
}
const seeded = await seededRepo(rowSeeds);
const manySeeds = Array.from({ length: 30 }, (_, i) => ["LUDIARS/Bulk", i + 1, `bulk ${i + 1}`, ["approved", "needs_review", "reviewing", "none"][i % 4],
  ["success", "failure", "pending", "unknown"][i % 4], i % 7 === 0 ? "merged" : "open", 3000 + i, i % 3 === 0 ? `s-${i}` : null, null, i % 7 === 0 ? 2000 + i : null]);
const many = await seededRepo(manySeeds);
const empty = await seededRepo([]);
setNowSec(1765681200);
const queues = {
  seeded: await buildPrQueue(seeded.repo),
  many: await buildPrQueue(many.repo),
  empty: await buildPrQueue(empty.repo),
  seeded_merged_limit_1: await buildPrQueue(seeded.repo, 1),
};
const mention = (row) => (row.author_session_id ? `<#chan-${row.author_session_id}>` : null);
out.queue = {
  now: 1765681200,
  seeds: { seeded: rowSeeds, many: manySeeds, empty: [] },
  buckets: rowSeeds.map((s) => ({ review_state: s[3], bucket: bucketOf({ review_state: s[3] }) }))
    .concat(["weird", null].map((review) => ({ review_state: review, bucket: bucketOf({ review_state: review }) }))),
  results: plain(queues),
  renders: [
    ["seeded", {}], ["seeded", { showTimestamp: false }], ["seeded", { perSection: 1, mergedLimit: 1, allActiveLimit: 2 }],
    ["seeded", { heading: "PR キュー", mention: true }], ["many", {}], ["many", { mention: true, perSection: 3 }], ["empty", {}],
    ["empty", { showTimestamp: false }], ["seeded_merged_limit_1", {}],
  ].map(([name, opts]) => {
    const { mention: useMention, ...rest } = opts;
    return { queue: name, options: opts, markdown: renderPrQueueMarkdown(queues[name], useMention ? { ...rest, mentionFor: mention } : rest) };
  }),
};

// ---- PR キューのチャンネルの中身 (makeChatReadModel.getPrQueueSnapshot。作成者のチャンネルへのリンクと 2000 字の切り詰め) ----
{
  const snapshots = [];
  for (const [name, repo, channels] of [
    ["seeded", seeded.repo, { "s-a": "111", "s-b": null }],
    ["many", many.repo, { "s-0": "900", "s-3": "903" }],
    ["empty", empty.repo, {}],
  ]) {
    const model = makeChatReadModel({ prRecordsRepo: repo });
    const asked = [];
    const snap = await model.getPrQueueSnapshot({
      channelForSession: async (sessionId) => { asked.push(sessionId); return channels[sessionId] ?? null; },
    });
    snapshots.push({ name, channels, asked, content: snap.content });
  }
  // 長い本文の切り詰め (2000 字を超える本文): 長い題名の行をたくさん並べる
  const longSeeds = Array.from({ length: 40 }, (_, i) => ["LUDIARS/Long", i + 1, `とても長い題名 ${"x".repeat(70)} ${i}`, "needs_review", "unknown", "open", 5000 + i, null,
    `https://github.com/LUDIARS/Long/pull/${i + 1}`, null]);
  const long = await seededRepo(longSeeds);
  const model = makeChatReadModel({ prRecordsRepo: long.repo });
  const snap = await model.getPrQueueSnapshot({ channelForSession: async () => null });
  snapshots.push({ name: "long", seeds: longSeeds, channels: {}, asked: [], content: snap.content });
  out.channel_snapshots = { now: 1765681200, items: snapshots };
}

// ---- PR キューのチャンネルの投稿 (upsertPrQueueChannelMessage) ----
{
  const cases = [];
  for (const [name, stored, fetchFails, editFails] of [
    ["first", null, false, false], ["edit", "m-1", false, false], ["gone", "m-1", true, false], ["edit_fails", "m-1", false, true],
  ]) {
    const calls = [];
    const config = new Map(stored ? [["pr_queue_status_message_id", stored]] : []);
    const channel = {
      messages: {
        fetch: async (id) => {
          calls.push({ op: "fetch", id });
          if (fetchFails) throw new Error("Unknown Message");
          return { edit: async (payload) => { calls.push({ op: "edit", id, payload }); if (editFails) throw new Error("edit failed"); } };
        },
      },
      send: async (payload) => { calls.push({ op: "send", payload }); return { id: "m-new" }; },
    };
    await upsertPrQueueChannelMessage(channel, { content: "本文" }, (k) => config.get(k) ?? null, async (k, v) => { calls.push({ op: "set", key: k, value: v }); config.set(k, v); });
    cases.push({ name, stored, calls });
  }
  out.channel_upsert = cases;
}

// ---- gh の全体の取り込み (full-sync) ----
out.parse_search_prs = [
  JSON.stringify([
    { number: 1, title: "a", url: "https://github.com/o/r/pull/1", repository: { nameWithOwner: "o/r", name: "r" }, isDraft: false },
    { number: 2, repository: { name: "o/r2" }, isDraft: true },
    { number: 3, title: 5, url: 7, repository: { nameWithOwner: "noslash" } },
    { number: "4", repository: { nameWithOwner: "o/r" } },
    { title: "no number", repository: { nameWithOwner: "o/r" } },
    { number: 5, repository: null },
    { number: 6.5, repository: { nameWithOwner: "o/r" }, isDraft: "true" },
    null,
    { number: 7, repository: { nameWithOwner: "o/r", name: "ignored" }, title: "日本語", url: null },
  ]),
  "not json", "{}", "[]", "null", "[1, \"x\"]",
].map((stdout) => ({ stdout, result: parseSearchPrs(stdout) }));

// 偽の gh (PATH の先頭)。呼ばれた argv を記録して、決めた出力と終了コードを返す
const ghDir = mkdtempSync(join(tmpdir(), "cc-parity-gh-"));
const ghLog = join(ghDir, "calls.jsonl");
const ghScript = join(ghDir, "gh");
writeFileSync(ghScript, `#!/usr/bin/env node
const fs = require("node:fs");
fs.appendFileSync(process.env.FAKE_GH_LOG, JSON.stringify(process.argv.slice(2)) + "\\n");
const key = process.argv.slice(2).join(" ");
const table = JSON.parse(fs.readFileSync(process.env.FAKE_GH_TABLE, "utf8"));
const hit = table.find((e) => key.includes(e.match));
if (!hit) { process.stderr.write("no fake answer\\n"); process.exit(1); }
process.stdout.write(hit.stdout);
process.exit(hit.exit ?? 0);
`);
chmodSync(ghScript, 0o755);
const ghTable = join(ghDir, "table.json");
const origPath = process.env.PATH;
process.env.FAKE_GH_LOG = ghLog;
process.env.FAKE_GH_TABLE = ghTable;
function useGh(table, withGh = true) {
  writeFileSync(ghTable, JSON.stringify(table));
  if (existsSync(ghLog)) rmSync(ghLog);
  process.env.PATH = withGh ? `${ghDir}:${dirname(process.execPath)}` : dirname(process.execPath);
}
const ghCalls = () => (existsSync(ghLog) ? readFileSync(ghLog, "utf8").trim().split("\n").filter(Boolean).map((l) => JSON.parse(l)) : []);
const rowsOf = (raw) => raw.prepare("SELECT * FROM pr_records ORDER BY id").all().map((r) => ({ ...r }));

const searchOut = JSON.stringify([
  { number: 1, title: "既にある", url: "https://github.com/LUDIARS/Concordia/pull/1", repository: { nameWithOwner: "LUDIARS/Concordia" }, isDraft: false },
  { number: 2, title: "新しい", url: "https://github.com/LUDIARS/Concordia/pull/2", repository: { nameWithOwner: "LUDIARS/Concordia" }, isDraft: false },
  { number: 8, title: "url なし", repository: { nameWithOwner: "LUDIARS/Revisor" }, isDraft: true },
  { number: 9, title: "壊れた", repository: { nameWithOwner: "noslash" } },
]);
async function fullSyncCase(name, env, table, withGh = true) {
  const raw = freshDb();
  raw.prepare(`INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)
    VALUES ('LUDIARS/Concordia', 1, '既にある (古い題名)', 'open', 'unknown', 'none', 10, 10)`).run();
  const repo = new PrRecordsRepo(dbPort(raw));
  for (const k of ["CONCORDIA_PR_FULL_SYNC_ENABLED", "CONCORDIA_PR_SYNC_OWNER", "CONCORDIA_PR_FULL_SYNC_MIN", "CONCORDIA_PR_FULL_SYNC_LIMIT"]) delete process.env[k];
  Object.assign(process.env, env);
  useGh(table, withGh);
  setNowSec(2000);
  const handle = startPrFullSync({ prs: repo });
  let result;
  try { result = await handle.runOnce(); } finally { handle.stop(); }
  const calls = ghCalls();
  process.env.PATH = origPath;
  return { name, env, table, with_gh: withGh, now: 2000, calls, result, rows: rowsOf(raw) };
}
out.full_sync = [
  await fullSyncCase("default", {}, [{ match: "search prs", stdout: searchOut }]),
  await fullSyncCase("owner_and_limit", { CONCORDIA_PR_SYNC_OWNER: " Other ", CONCORDIA_PR_FULL_SYNC_LIMIT: "5000" }, [{ match: "search prs", stdout: "[]" }]),
  await fullSyncCase("limit_zero", { CONCORDIA_PR_FULL_SYNC_LIMIT: "0" }, [{ match: "search prs", stdout: "[]" }]),
  await fullSyncCase("limit_negative", { CONCORDIA_PR_FULL_SYNC_LIMIT: "-5" }, [{ match: "search prs", stdout: "[]" }]),
  await fullSyncCase("limit_text", { CONCORDIA_PR_FULL_SYNC_LIMIT: "abc" }, [{ match: "search prs", stdout: "[]" }]),
  await fullSyncCase("limit_fraction", { CONCORDIA_PR_FULL_SYNC_LIMIT: "12.7" }, [{ match: "search prs", stdout: "[]" }]),
  await fullSyncCase("gh_fails", {}, [{ match: "search prs", stdout: "", exit: 1 }]),
  await fullSyncCase("gh_missing", {}, [], false),
  await fullSyncCase("bad_json", {}, [{ match: "search prs", stdout: "oops" }]),
  await fullSyncCase("disabled", { CONCORDIA_PR_FULL_SYNC_ENABLED: "0" }, [{ match: "search prs", stdout: searchOut }]),
  await fullSyncCase("empty_owner", { CONCORDIA_PR_SYNC_OWNER: "  " }, [{ match: "search prs", stdout: searchOut }]),
];

// ---- 状態の同期 (reconcile) ----
const ghPr = (over) => ({
  number: 1, title: "t", url: "https://github.com/LUDIARS/Concordia/pull/1", state: "OPEN", headRefName: "feat/x", headRefOid: "sha1", baseRefName: "main",
  additions: 1, deletions: 2, changedFiles: 3, reviewDecision: null, statusCheckRollup: [], mergedAt: null, closedAt: null, isDraft: false, isCrossRepository: false, ...over,
});
const concordiaList = [
  ghPr({ number: 1, title: "マージした", state: "MERGED", reviewDecision: "APPROVED", mergedAt: "2026-12-10T01:02:03Z", closedAt: "2026-12-10T01:02:03Z",
    statusCheckRollup: [{ name: "build", status: "COMPLETED", conclusion: "SUCCESS" }] }),
  ghPr({ number: 2, title: "", state: "open", isDraft: true, reviewDecision: "CHANGES_REQUESTED", statusCheckRollup: [{ status: "IN_PROGRESS", conclusion: "" }] }),
  ghPr({ number: 3, title: "新規 (同期で見つけた)", state: "CLOSED", closedAt: "not a date", reviewDecision: "REVIEW_REQUIRED",
    statusCheckRollup: [{ status: "COMPLETED", conclusion: "TIMED_OUT" }], headRefName: undefined, url: undefined }),
  ghPr({ number: 4, title: "ci の分け方", reviewDecision: "weird", statusCheckRollup: [{ context: "legacy", state: "SUCCESS" }, { state: "PENDING" }] }),
  ghPr({ number: 5, statusCheckRollup: [{ state: "ERROR" }], additions: undefined, deletions: undefined, changedFiles: undefined, reviewDecision: undefined }),
  ghPr({ number: 6, statusCheckRollup: [{ conclusion: "CANCELLED", status: "COMPLETED" }, { state: "FAILURE" }] }),
  ghPr({ number: 7, statusCheckRollup: [{ status: "COMPLETED", conclusion: "NEUTRAL" }, { status: "COMPLETED", conclusion: "SKIPPED" }], mergedAt: "2026-12-10T01:02:03.999+09:00" }),
  ghPr({ number: 8, statusCheckRollup: null, state: undefined, isDraft: undefined }),
  ghPr({ number: 9, statusCheckRollup: [{ status: "QUEUED" }], baseRefName: "develop", state: "MERGED", headRefOid: undefined }),
];
async function reconcileCase(name, seeds, lists, env = {}) {
  const raw = freshDb();
  for (const [repoOrigin, number, title, state, ci, review, author] of seeds) {
    raw.prepare(`INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, author_session_id, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, 10, 10)`).run(repoOrigin, number, title, state, ci, review, author);
  }
  const repo = new PrRecordsRepo(dbPort(raw));
  for (const k of ["CONCORDIA_PR_RECONCILE_ENABLED", "CONCORDIA_PR_RECONCILE_MIN"]) delete process.env[k];
  Object.assign(process.env, env);
  const asked = [];
  setNowSec(3000);
  const handle = startPrReconciler({
    prs: repo,
    sessions: { listSessions: async () => [] },
    fetchPrsForOrigin: async (origin) => {
      asked.push(origin);
      const list = lists[origin];
      if (list === undefined || list === "throw") throw new Error("gh failed");
      return list;
    },
    nowSec: () => 3000,
  });
  let result;
  try { result = await handle.runOnce(); } finally { handle.stop(); }
  return { name, seeds, lists, env, now: 3000, asked, result, rows: rowsOf(raw) };
}
const reconcileSeeds = [
  ["LUDIARS/Concordia", 1, "マージ前", "open", "pending", "needs_review", "sess-1"],
  ["LUDIARS/Concordia", 2, "下書き前", "open", "unknown", "approved", null],
  ["LUDIARS/Concordia", 4, "ci", "open", "unknown", "reviewing", null],
  ["LUDIARS/Concordia", 5, "ci2", "draft", "unknown", "none", null],
  ["LUDIARS/Concordia", 6, "ci3", "open", "unknown", "none", null],
  ["LUDIARS/Concordia", 7, "ci4", "open", "unknown", "none", null],
  ["LUDIARS/Concordia", 8, "ci5", "open", "unknown", "none", null],
  ["LUDIARS/Concordia", 9, "develop", "open", "unknown", "none", null],
  ["LUDIARS/Broken", 1, "gh が失敗する", "open", "unknown", "none", null],
  ["not-owner-repo", 1, "owner/repo でない", "open", "unknown", "none", null],
  ["LUDIARS/Done", 1, "閉じたので対象外", "merged", "success", "approved", null],
];
out.reconcile = [
  await reconcileCase("mapping", reconcileSeeds, { "LUDIARS/Concordia": concordiaList, "LUDIARS/Broken": "throw" }),
  await reconcileCase("no_changes", [["o/r", 1, "x", "open", "unknown", "none", null]], { "o/r": [] }),
  await reconcileCase("disabled", reconcileSeeds, { "LUDIARS/Concordia": concordiaList }, { CONCORDIA_PR_RECONCILE_ENABLED: "0" }),
  await reconcileCase("empty", [], {}),
];
// 既定の取得 (gh pr list) の argv と、出力が配列でないとき
{
  const raw = freshDb();
  raw.prepare(`INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)
    VALUES ('LUDIARS/Concordia', 1, 'x', 'open', 'unknown', 'none', 10, 10), ('LUDIARS/Revisor', 2, 'y', 'open', 'unknown', 'none', 10, 10)`).run();
  const repo = new PrRecordsRepo(dbPort(raw));
  delete process.env.CONCORDIA_PR_RECONCILE_ENABLED;
  useGh([
    { match: "--repo LUDIARS/Concordia", stdout: JSON.stringify([ghPr({ number: 1, title: "gh の題名", reviewDecision: "APPROVED" })]) },
    { match: "--repo LUDIARS/Revisor", stdout: "{\"not\":\"array\"}" },
  ]);
  setNowSec(3100);
  const handle = startPrReconciler({ prs: repo, sessions: { listSessions: async () => [] } });
  let result;
  try { result = await handle.runOnce(); } finally { handle.stop(); }
  const calls = ghCalls();
  process.env.PATH = origPath;
  out.reconcile_gh = { now: 3100, calls, result, rows: rowsOf(raw) };
  useGh([{ match: "--repo", stdout: "not json" }]);
  const raw2 = freshDb();
  raw2.prepare(`INSERT INTO pr_records (repo_origin, number, title, state, ci_status, review_state, created_at, updated_at)
    VALUES ('LUDIARS/Concordia', 1, 'x', 'open', 'unknown', 'none', 10, 10)`).run();
  const handle2 = startPrReconciler({ prs: new PrRecordsRepo(dbPort(raw2)), sessions: { listSessions: async () => [] } });
  try { out.reconcile_gh_bad_json = { result: await handle2.runOnce(), rows: rowsOf(raw2) }; } finally { handle2.stop(); }
  process.env.PATH = origPath;
}
rmSync(ghDir, { recursive: true, force: true });

// ---- Revisor の一覧の読み取り ----
const lp = (over) => ({
  id: "lp-1", number: 1, repository: "LUDIARS/Concordia", title: "題名", author: "a", status: "open", checkStatus: "queued", draft: false, headRef: "feat/x",
  baseRef: "main", headSha: "h", reviewedHeadSha: null, reviewer: null, labels: [], reasons: [], advisories: [], humanQuestion: null,
  createdAt: "2026-12-01T00:00:00.000Z", updatedAt: "2026-12-02T00:00:00.000Z", sessionId: null, reviewLane: "standard", ...over,
});
const openRows = [
  lp({ id: "lp-1", number: 1, checkStatus: "running", localPath: "E:/secret/path", mergeCommitSha: "m1", labels: ["x", 1, "y"], reasons: "nope", reviewLane: "fast", sessionId: "s-1" }),
  lp({ id: "lp-2", number: 2, title: 5, author: null, status: undefined, checkStatus: undefined, draft: "yes", humanQuestion: 3, reviewLane: "weird" }),
  { id: "broken", number: "3", repository: "o/r" },
  { id: 4, number: 4, repository: "o/r" },
  null,
  "text",
  lp({ id: "lp-5", number: 5, repository: "LUDIARS/Revisor", checkStatus: "action_required", headRef: "fix/y", mergeCommitSha: null }),
];
const summaryRows = [
  { id: "lp-9", number: 9, repository: "LUDIARS/Concordia", status: "merged", checkStatus: "test_ok", title: "マージ済み", updatedAt: "2026-12-05T00:00:00.000Z" },
  { id: "lp-1", number: 1, repository: "LUDIARS/Concordia", status: "open", checkStatus: "running" },
  { id: "lp-8", number: 8, repository: "LUDIARS/Concordia", status: "closed", checkStatus: "failed" },
];
const J = (body, status = 200) => ({ status, body: typeof body === "string" ? body : JSON.stringify(body) });
const revisorScenarios = [
  { name: "ok", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J({ pullRequests: openRows }), "?view=summary&state=all": J({ pullRequests: summaryRows }) } },
  { name: "catalog_port", service: { code: "revisor", port: null, catalog_snapshot: { port: 4301 } }, routes: { "?state=open": J({ pullRequests: [] }), "?view=summary&state=all": J({ pullRequests: [] }) } },
  { name: "summary_fails", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J({ pullRequests: openRows }), "?view=summary&state=all": J({ error: "slow" }, 503) } },
  { name: "summary_unreachable", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J({ pullRequests: [openRows[0]] }), "?view=summary&state=all": { throw: "fetch failed" } } },
  { name: "summary_not_array", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J({ pullRequests: [openRows[0]] }), "?view=summary&state=all": J({ pullRequests: {} }) } },
  { name: "open_http_error", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J({ error: "boom" }, 500), "?view=summary&state=all": J({ pullRequests: summaryRows }) } },
  { name: "open_http_error_no_detail", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J("<html>", 502), "?view=summary&state=all": J({ pullRequests: [] }) } },
  { name: "open_error_not_string", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J({ error: { code: 1 } }, 400), "?view=summary&state=all": J({ pullRequests: [] }) } },
  { name: "open_not_array", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J({ pullRequests: "x" }), "?view=summary&state=all": J({ pullRequests: [] }) } },
  { name: "open_not_json", service: { code: "revisor", port: 4300 }, routes: { "?state=open": J("not json"), "?view=summary&state=all": J({ pullRequests: [] }) } },
  { name: "open_unreachable", service: { code: "revisor", port: 4300 }, routes: { "?state=open": { throw: "fetch failed" }, "?view=summary&state=all": J({ pullRequests: [] }) } },
  { name: "no_service", service: null, routes: {} },
  { name: "no_port", service: { code: "revisor", port: null, catalog_snapshot: { port: null } }, routes: {} },
  { name: "excubitor_fails", service: { throw: "excubitor GET /api/v1/services/revisor failed: 500 down" }, routes: {} },
];
function revisorClientFor(scenario, calls) {
  const excubitor = {
    findService: async (code) => {
      calls.push({ excubitor: code });
      if (scenario.service && scenario.service.throw) throw new Error(scenario.service.throw);
      return scenario.service;
    },
  };
  const fetchImpl = async (url, init) => {
    const u = new URL(url);
    calls.push({ url, headers: init?.headers ?? null });
    const route = scenario.routes[u.search] ?? scenario.routes[u.pathname];
    if (!route) throw new TypeError("fetch failed");
    if (route.throw) throw new TypeError(route.throw);
    return new Response(route.body, { status: route.status, headers: { "content-type": "application/json" } });
  };
  return new RevisorClient({ excubitor, fetchImpl, token: () => "workflow-secret" });
}

// Hono の代わりに口を選んで呼ぶ (GET だけ)
async function callRouter(router, prefix, url) {
  const u = new URL(url, "http://127.0.0.1");
  const rest = u.pathname.slice(prefix.length) || "/";
  const route = router.routes.find((r) => r.method === "GET" && r.path === rest);
  if (!route) return { status: 404, body: "404 Not Found", text: true };
  const c = {
    req: { query: (name) => u.searchParams.get(name) ?? undefined, param: () => undefined },
    json: (body, status = 200) => ({ status, body: JSON.stringify(body) }),
  };
  try {
    return await route.handler(c);
  } catch (e) {
    return { status: 500, body: "Internal Server Error", text: true, thrown: errorOf(e) };
  }
}
out.revisor = [];
for (const scenario of revisorScenarios) {
  const calls = [];
  const client = revisorClientFor(scenario, calls);
  const run = async (fn) => { try { return { result: plain(await fn()) }; } catch (e) { return { error: errorOf(e), reason: e?.reason ?? null, status: e?.status ?? null }; } };
  const list = await run(() => client.listLocalPrs());
  const listCalls = calls.splice(0);
  const open = await run(() => client.listOpenLocalPrs());
  const openCalls = calls.splice(0);
  const base = await run(() => client.baseUrl());
  calls.splice(0);
  const router = prsRouter({ prs: seeded.repo, revisor: client });
  const route = await callRouter(router, "/v1/prs", "/v1/prs/revisor");
  calls.splice(0);
  const digestAll = await callRouter(router, "/v1/prs", "/v1/prs/revisor/digest");
  const digestScoped = await callRouter(router, "/v1/prs", "/v1/prs/revisor/digest?repository=https%3A%2F%2Fgithub.com%2Fludiars%2Fconcordia.git");
  out.revisor.push({ ...scenario, list, list_calls: listCalls, open, open_calls: openCalls, base_url: base, route, digest_all: digestAll, digest_scoped: digestScoped });
}
// Revisor が無い構成 (reader 未注入)
{
  const router = prsRouter({ prs: seeded.repo });
  out.revisor_unconfigured = {
    route: await callRouter(router, "/v1/prs", "/v1/prs/revisor"),
    digest: await callRouter(router, "/v1/prs", "/v1/prs/revisor/digest?repository=o/r"),
  };
}

// ---- 重ね合わせ ----
const pr = (id, status = "open", extra = {}) => lp({ id, number: Number(id.replace(/\D/g, "")) || 0, status, ...extra });
out.overlay = [
  { summaries: null, open: [pr("a1"), pr("a2")] },
  { summaries: [pr("s1", "merged"), pr("a1", "open", { title: "要約" }), pr("s2", "closed")], open: [pr("a1", "open", { title: "詳細" }), pr("a9")] },
  { summaries: [], open: [pr("a1")] },
  { summaries: [pr("s1", "merged")], open: [] },
  { summaries: [pr("a1"), pr("a1", "open", { title: "dup" })], open: [pr("a1", "open", { title: "detail" })] },
].map((c) => ({ ...c, result: overlayOpenDetails(c.summaries, c.open) }));

// ---- Revisor local PR の一覧の Markdown ----
const listingPrs = [
  lp({ id: "1", number: 1, checkStatus: "test_ok", updatedAt: "2026-12-03T00:00:00.000Z", title: "Test OK のもの" }),
  lp({ id: "2", number: 2, checkStatus: "action_required", updatedAt: "2026-12-01T00:00:00.000Z", title: "要対応 *強調* _x_ `code` [link](u) #h <b>&amp; @everyone" }),
  lp({ id: "3", number: 3, checkStatus: "failed", headRef: "fix/a-b.c", updatedAt: "2026-12-02T00:00:00.000Z" }),
  lp({ id: "4", number: 4, checkStatus: "running", reviewLane: "fast", repository: "https://github.com/LUDIARS/Concordia.git" }),
  lp({ id: "5", number: 5, checkStatus: "queued", repository: "E:/Document/Ars/Secret", title: "  ", headRef: "" }),
  lp({ id: "6", number: 6, checkStatus: "mystery\u0007state", repository: "LUDIARS/Revisor", updatedAt: "2026-12-04T00:00:00.000Z" }),
  lp({ id: "7", number: 7, checkStatus: "queued", repository: "LUDIARS/Revisor", updatedAt: "2026-12-06T00:00:00.000Z", title: "改行\nと\tタブ" }),
  lp({ id: "8", number: 8, status: "merged", checkStatus: "test_ok", updatedAt: "2026-12-07T00:00:00.000Z", title: "マージ 8" }),
  lp({ id: "9", number: 9, status: "merged", checkStatus: "test_ok", updatedAt: "2026-12-08T00:00:00.000Z", title: "" }),
  lp({ id: "10", number: 10, status: "closed", checkStatus: "failed" }),
  ...Array.from({ length: 6 }, (_, i) => lp({ id: `m${i}`, number: 100 + i, status: "merged", updatedAt: `2026-11-0${i + 1}T00:00:00.000Z`, title: `古いマージ ${i}`, repository: "LUDIARS/Actio" })),
];
const bulkListing = Array.from({ length: 20 }, (_, i) => lp({ id: `b${i}`, number: 200 + i, checkStatus: ["queued", "running", "test_ok"][i % 3],
  updatedAt: `2026-12-${String(10 + (i % 9)).padStart(2, "0")}T00:00:00.000Z` }));
out.listing = {
  guidance: REVISOR_PR_GUIDANCE,
  renders: [
    [listingPrs, {}], [listingPrs, { repository: "LUDIARS/Revisor" }], [listingPrs, { repository: "git@github.com:ludiars/concordia.git" }],
    [listingPrs, { repository: "  " }], [listingPrs, { repository: "E:/Document/Ars/Secret" }], [listingPrs, { limit: 2 }], [listingPrs, { limit: 0 }],
    [listingPrs, { limit: -1 }], [listingPrs, { limit: 1.5 }], [[], {}], [bulkListing, {}], [bulkListing, { repository: "nobody/none" }],
  ].map(([prs, options]) => ({ prs, options, markdown: renderRevisorLocalPrListMarkdown(prs, options) })),
  digests: [
    { reader: "none", options: {} },
    { reader: "throws", options: {} },
    { reader: "ok", options: {} },
    { reader: "ok", options: { repository: "LUDIARS/Revisor" } },
  ].map(({ reader, options }) => ({ reader, options })),
};
for (const d of out.listing.digests) {
  const reader = d.reader === "none" ? undefined
    : d.reader === "throws" ? { listLocalPrs: async () => { throw new Error("boom"); } }
      : { listLocalPrs: async () => listingPrs };
  d.result = await buildRevisorLocalPrDigest(reader, d.options);
}
// 口の repository の検査
{
  const router = prsRouter({ prs: seeded.repo, revisor: { listLocalPrs: async () => listingPrs, baseUrl: async () => "http://127.0.0.1:4300" } });
  out.digest_route = [];
  for (const q of ["", "?repository=", "?repository=%20%20", "?repository=LUDIARS%2FRevisor", "?repository=ludiars/revisor", "?repository=E%3A%2Fx",
    "?repository=..%2Fx", "?repository=o%2F..", "?repository=.%2Fr", "?repository=a%2Fb%2Fc", `?repository=o%2F${"r".repeat(254)}`, `?repository=o%2F${"r".repeat(252)}`,
    "?repository=https%3A%2F%2Fgithub.com%2Fo%2Fr"]) {
    out.digest_route.push({ query: q, response: await callRouter(router, "/v1/prs", `/v1/prs/revisor/digest${q}`) });
  }
}

// ---- 口 (/v1/prs・/digest・/list) ----
{
  const router = prsRouter({ prs: seeded.repo });
  setNowSec(1765681200);
  out.routes = { now: 1765681200, items: [] };
  for (const url of ["/v1/prs", "/v1/prs?repo=o/r", "/v1/prs?author=s-b", "/v1/prs?repo=o/r&author=s-c", "/v1/prs?repo=%20&author=", "/v1/prs?repo=none/none",
    "/v1/prs/digest", "/v1/prs/list", "/v1/prs/list?state=open", "/v1/prs/list?state=open,%20merged,bogus", "/v1/prs/list?state=bogus", "/v1/prs/list?state=,",
    "/v1/prs/list?repo=o/r&limit=2", "/v1/prs/list?author=s-a", "/v1/prs/list?limit=0", "/v1/prs/list?limit=-3", "/v1/prs/list?limit=2.9", "/v1/prs/list?limit=abc",
    "/v1/prs/list?limit=1e1", "/v1/prs/list?limit=%201%20", "/v1/prs/list?limit=0x2", "/v1/prs/list?limit=", "/v1/prs/list?limit=Infinity"]) {
    out.routes.items.push({ url, response: await callRouter(router, "/v1/prs", url) });
  }
}

// ---- Revisor の設定 (/v1/admin/revisor/config の GET) ----
{
  // 暗号文は乱数の iv を含むので、一度作った値を固定で持つ (作り直しても期待値が変わらないように)。
  // "parity-key" で "  workflow-token  " と "   "、"other-key" で "x" を暗号化したもの
  const box = new SecretBox(resolveSecretKey({ envValue: "parity-key", keyFile: "/nonexistent" }));
  const encrypted = "enc:v1:48z2pKRZzX6iYkM8:oHTfMj2ZJV7tTC726L93zg==:m1dNSBI0s0b8ofnONpU6+6u+";
  const blank = "enc:v1:ldpczCCPV19zY6CC:Dd6y+k5Y+zdap+cW0EGP/Q==:VffV";
  const wrongKey = "enc:v1:+mnmvpToBhn7fm29:NBCBxd8jOKvSIiZveS9RSA==:9Q==";
  const stores = [
    ["none", null], ["encrypted", encrypted], ["encrypted_blank", blank], ["plain", "plain-token"], ["plain_blank", "  "], ["wrong_key", wrongKey],
    ["malformed", "enc:v1:abc"], ["empty", ""],
  ];
  out.revisor_config = { key_env: "parity-key", items: [] };
  for (const [name, value] of stores) {
    const repo = { get: (k) => (k === "workflow_token_enc" ? value : null) };
    const router = revisorAdminRouter({ config: repo, secretBox: box });
    out.revisor_config.items.push({
      name, stored: value, status: revisorConfigStatus(repo, box), token: resolveRevisorWorkflowToken(repo, box),
      route: await callRouter(router, "/v1/admin/revisor", "/v1/admin/revisor/config"),
    });
  }
}

// ---- Revisor の /health の確かめと、退避の失敗の文 (P7e の書く側が使う) ----
out.endpoint = {
  health: [
    { ok: true, service: "revisor" }, { ok: true, service: "Revisor" }, { ok: "true", service: "revisor" }, { ok: true }, { service: "revisor" }, null, "revisor", [],
    { ok: true, service: "revisor", extra: 1 },
  ].map((body) => ({ body, result: isRevisorHealth(body) })),
  unresolved: [],
};
for (const [name, find, declared] of [["excubitor_throws", "throw", 4300], ["no_port", null, null], ["no_port_with_declared", { code: "revisor", port: null }, 4300]]) {
  const resolver = new RevisorEndpointResolver({
    excubitor: { findService: async () => { if (find === "throw") throw new Error("fetch failed ECONNREFUSED"); return find; } },
    declaredPort: async () => declared,
    fetchImpl: async () => { throw new TypeError("fetch failed"); },
    now: () => 1000,
  });
  try { await resolver.resolvePort(); out.endpoint.unresolved.push({ name, error: null }); } catch (e) { out.endpoint.unresolved.push({ name, error: errorOf(e), reason: e.reason }); }
}

// ---- Discord の /prs と /rv-prs、Slack の /concordia prs (自分の口を fetch で呼ぶ) ----
{
  let currentRouter = null;
  globalThis.fetch = async (url) => {
    const u = new URL(url);
    const res = await callRouter(currentRouter, "/v1/prs", u.pathname + u.search);
    return new Response(res.body, { status: res.status, headers: { "content-type": "application/json" } });
  };
  async function runCommand(command, options = {}) {
    let deferred = null;
    let reply = null;
    const interaction = {
      options: { getString: (name) => options[name] ?? null },
      deferReply: async (payload) => { deferred = payload; },
      editReply: async (payload) => { reply = payload; },
    };
    await command.execute(interaction, { concordiaUrl: "http://127.0.0.1:1" });
    return { deferred, reply };
  }
  const longRows = Array.from({ length: 60 }, (_, i) => ["LUDIARS/Long", i + 1, `長い題名の PR ${"あ".repeat(60)} ${i}`, "needs_review", "unknown", "open", 7000 + i, null,
    `https://github.com/LUDIARS/Long/pull/${i + 1}`, null]);
  const longRepo = (await seededRepo(longRows)).repo;
  setNowSec(1765681200);
  out.commands = { now: 1765681200, prs: [], rv_prs: [], slack: [] };
  for (const [name, repo] of [["seeded", seeded.repo], ["empty", empty.repo], ["long", longRepo]]) {
    currentRouter = prsRouter({ prs: repo });
    out.commands.prs.push({ name, ...(await runCommand(prsCommand)), seeds: name === "long" ? longRows : undefined });
    out.commands.slack.push({ name, reply: await runSlackSlash({ concordiaUrl: "http://127.0.0.1:1" }, "prs") });
  }
  out.commands.slack.push({ name: "pr_alias", reply: await runSlackSlash({ concordiaUrl: "http://127.0.0.1:1" }, "pr extra") });
  {
    const failing = { listActive: async () => { throw new Error("db"); }, listRecentlyMerged: async () => [] };
    currentRouter = prsRouter({ prs: failing });
    out.commands.slack.push({ name: "failing", reply: await runSlackSlash({ concordiaUrl: "http://127.0.0.1:1" }, "prs") });
  }
  const longListing = Array.from({ length: 30 }, (_, i) => lp({ id: `L${i}`, number: 300 + i, title: `とても長い Revisor の題名 ${"い".repeat(40)} ${i}`, checkStatus: "queued",
    updatedAt: `2026-12-${String(10 + (i % 9)).padStart(2, "0")}T00:00:00.000Z` }));
  for (const [name, reader, options] of [
    ["ok", { listLocalPrs: async () => listingPrs, baseUrl: async () => "x" }, {}],
    ["scoped", { listLocalPrs: async () => listingPrs, baseUrl: async () => "x" }, { repository: "  LUDIARS/Revisor  " }],
    ["invalid_repository", { listLocalPrs: async () => listingPrs, baseUrl: async () => "x" }, { repository: "E:/x" }],
    ["down", { listLocalPrs: async () => { throw new Error("ECONNREFUSED 127.0.0.1:4300"); }, baseUrl: async () => "x" }, {}],
    ["unconfigured", undefined, {}],
    ["long", { listLocalPrs: async () => longListing, baseUrl: async () => "x" }, {}],
  ]) {
    currentRouter = prsRouter({ prs: seeded.repo, revisor: reader });
    out.commands.rv_prs.push({ name, options, ...(await runCommand(rvPrsCommand, options)), prs: name === "long" ? longListing : undefined });
  }
  // discord.js は代わりで通しているので、名前と説明は TS の元の文から抜き出す (setName / setDescription の並び)
  const builderText = (file) => [...readFileSync(new URL(file, src), "utf8").matchAll(/\.(setName|setDescription|setRequired)\(("(?:[^"\\]|\\.)*"|true|false)\)/g)]
    .map((m) => [m[1], JSON.parse(m[2])]);
  out.commands.definitions = { prs: builderText("discord/commands/prs.ts"), rv_prs: builderText("discord/commands/rv-prs.ts") };
}

Date.now = realNow;
const fixture = { note: "TS 版 (src/) で書き出した P7d の期待値。native/parity/tools/prs.mjs で作り直す", ...out };
process.stdout.write(`${JSON.stringify(fixture, null, 1)}\n`);
