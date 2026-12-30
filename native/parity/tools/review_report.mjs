// P7j の突き合わせの期待値を TS 版で書き出す (計画の決定 46)。
//   node --experimental-transform-types --no-warnings native/parity/tools/review_report.mjs > native/parity/fixtures/review_report.json
// パッケージは入れない。ts-loader.mjs・zod-lite.mjs はそのまま使い、"discord.js" だけはこの道具の中で小さな代わり
// (何でも通す builder と、添付の中身を覚える AttachmentBuilder) に差し替える。DB は node:sqlite に TS 版の移行を全部当てる。
// 動かすのは TS 版そのもの: 審査レポートの語・時刻・分割・記録の読み方 (src/discord/test-forum-report-*.ts)、
// 文書と投稿への分け方 (reviewDocuments・reportMessages)、受領の照合 (settleReceipts)、受領の台帳 (discord-review-report-receipts-repo.ts)、
// スレッドへの配送 (postReviewDocuments を偽のスレッドで)、マージの操作 (test-forum-merge-action.ts を偽の interaction と Revisor で)、
// 突き合わせのレポート・操作面の呼び順 (test-forum-reconcile.ts を記録するだけの面で)。
// 操作面の中身 (renderTestForumControls) は C++ 版では provider・effort の選択とテスト開始を出さないので、記録では
// "controls" (操作面の描き直し) と "merge_button" (マージのボタン 1 つ) と "clear" (部品を外す) の語にして比べる。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const DISCORD_STUB = `
export const ChannelType = { GuildText: 0, DM: 1, GuildVoice: 2, GuildCategory: 4, GuildAnnouncement: 5, AnnouncementThread: 10, PublicThread: 11, PrivateThread: 12, GuildForum: 15 };
export const ButtonStyle = { Primary: 1, Secondary: 2, Success: 3, Danger: 4, Link: 5 };
export class DiscordAPIError extends Error { constructor(code, message) { super(message); this.code = code; } }
class Builder { constructor() { this.calls = []; return new Proxy(this, { get: (t, k) => (k in t ? t[k] : (...a) => { t.calls.push([k, a]); return t.__proxy; }) }); } }
function make(kind) { const b = new Builder(); b.__proxy = b; b.kind = kind; return b; }
export function ActionRowBuilder() { return make("row"); }
export function ButtonBuilder() { return make("button"); }
export function StringSelectMenuBuilder() { return make("select"); }
export class AttachmentBuilder { constructor(buffer, options) { this.text = Buffer.from(buffer).toString("utf8"); this.name = options?.name ?? null; } }
export default {};
`;
register(`data:text/javascript,${encodeURIComponent(`
export async function resolve(specifier, context, next) {
  if (specifier === "discord.js") return { url: "concordia-review-report:discord.js", shortCircuit: true };
  return next(specifier, context);
}
export async function load(url, context, next) {
  if (url === "concordia-review-report:discord.js") return { format: "module", source: ${JSON.stringify(DISCORD_STUB)}, shortCircuit: true };
  return next(url, context);
}`)}`);

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
Date.now = () => NOW_MS;

const schema = await load("db/schema.ts");
const { makeDiscordTestSurfacesRepo } = await load("db/discord-test-surfaces-repo.ts");
const { makeDiscordReviewReportReceiptsRepo } = await load("db/discord-review-report-receipts-repo.ts");
const { RevisorTestWorkflowClient } = await load("pr/revisor-test-workflow-client.ts");
const { RevisorMergeError } = await load("pr/revisor-merge-outcome.ts");
const { buildTestForumCandidates, reconcileTestForum } = await load("discord/test-forum-reconcile.ts");
const labels = await load("discord/test-forum-labels.ts");
const { splitReviewText, reviewDocuments } = await load("discord/test-forum-report.ts");
const { readEntryContent, humanizeMaskedLines } = await load("discord/test-forum-report-content.ts");
const { reportMessages } = await load("discord/test-forum-report-delivery.ts");
const { settleReceipts, receiptHistoryWindow } = await load("discord/test-forum-report-receipts.ts");
const { postReviewDocuments } = await load("discord/test-forum-report-thread.ts");
const { mergeTest } = await load("discord/test-forum-merge-action.ts");
const mergeMessages = await load("discord/test-forum-merge-messages.ts");
const controls = await load("discord/test-forum-controls.ts");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));

// ---- DB の口 (test_forum.mjs と同じ) ----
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
  const port = {
    kind: "sqlite",
    query: async (sql, params = []) => raw.prepare(sql).all(...params).map((row) => ({ ...row })),
    exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
  };
  port.transaction = async (fn) => {
    raw.exec("BEGIN IMMEDIATE");
    try { const r = await fn(port); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
  };
  return port;
}
function freshDb() {
  const raw = new DatabaseSync(":memory:");
  schema.applyMigrations(betterSqlite(raw));
  return raw;
}

// ---- 表の形 ----
{
  const db = freshDb();
  out.schema = {};
  for (const table of ["discord_review_report_receipts", "discord_review_report_threads"]) {
    out.schema[table] = {
      sql: db.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?").get(table).sql,
      columns: db.prepare(`PRAGMA table_info(${table})`).all().map((c) => ({ ...c })),
    };
  }
}

// ---- 語・時刻・所要・分割 ----
out.labels = {
  result: ["passed", "failed", "skipped", "running", "weird", ""].map((s) => ({ s, label: labels.checkResultLabel(s) })),
  entry: ["running", "passed", "skipped", "failed", "action_required", "x"].map((s) => ({ s, label: labels.reportEntryStatusLabel(s) })),
  stage: ["anatomia", "tests", "security", "review", "leakage", "custom"].map((s) => ({ s, label: labels.reviewStageLabel(s) })),
  security: ["passed", "failed", "skipped", "warn"].map((s) => ({ s, label: labels.securityStatusLabel(s) })),
  time: ["2026-12-14T03:04:05.678Z", "2026-12-31T20:00:00Z", "2026-12-14T03:04:05+09:00", "2026-12-14T03:04Z", "2026-12-14", "not a date", ""]
    .map((s) => ({ s, text: labels.formatReportTime(s) })),
  duration: [0, 499, 500, 1499.9, 1500, 61234, -1, null].map((ms) => ({ ms, text: labels.formatDuration(ms) })),
};
out.split = [];
for (const [text, limit] of [
  ["", 5], ["abcdef", 2], ["abcdefg", 3], ["あいうえお", 2], ["a😀b😀c", 2], ["😀😀😀", 3], ["x".repeat(10), 10], ["ab", 1],
]) {
  let result;
  try { result = { parts: splitReviewText(text, limit) }; } catch (e) { result = { error: errorOf(e) }; }
  out.split.push({ text, limit, ...result });
}

// ---- 記録の読み方 ----
out.content = [];
for (const content of [
  "[redacted: token]", "  [redacted: a, b]  ", "[redacted: ]", "null", "{\"a\": 1}", "[1, 2]", "{broken", "{\n\"a\": 1,\n[redacted: key]\n}",
  "plain text", "line1\n[redacted: x]\nline3", "[redacted: x]\r\nnext", " [redacted: y] \n", "{not json but [redacted: z]",
]) {
  const read = readEntryContent(content);
  out.content.push({ content, read: plain(read) });
}
out.humanize = ["a\n[redacted: x]\nb", "[redacted: x]", "x [redacted: y]", "[redacted: a]\n[redacted: b]"].map((t) => ({ text: t, out: humanizeMaskedLines(t) }));

// ---- Revisor の行 ----
const SHA = (c) => c.repeat(40);
const repositoriesBody = { repositories: [{ repository: "LUDIARS/Concordia", rootPath: "E:/Document/Ars/Concordia" }, { repository: "LUDIARS/Revisor", rootPath: "/srv/ludiars/Revisor" }] };
const entry = (id, status, content, over = {}) => ({ id, kind: id.startsWith("stage:") ? "stage" : id, label: over.label ?? id, status, at: over.at ?? "2026-12-14T01:02:03.000Z", content: typeof content === "string" ? content : JSON.stringify(content) });
const reviewerOutput = "## 所見\n問題はありません。\n- token=abc は伏せる";
const longText = `${"長い出力の行です。".repeat(140)}😀${"続き".repeat(400)}`;
const richReport = {
  version: 1, attemptId: "attempt-7", headSha: SHA("a"),
  entries: [
    entry("review-start", "running", "Review started."),
    entry("stage:anatomia", "passed", {
      domains: ["control", { name: "desk" }, 5], verify: { pass: false, gates: [{ name: "layer", pass: false, message: "依存の向きが逆" }, { id: "size", status: "ok" }, "生の行", {}] },
      changedViolations: [{ severity: "error", message: "禁止の import", file: "src/a.ts", line: 12 }, { rule: "naming", path: "src/b.ts" }, "生の違反", {}],
      changedFunctions: [{ name: "run", file: "src/a.ts", line: 3 }, { qualifiedName: "A::b" }, { id: "f3", path: "x.cpp" }, "raw"],
    }),
    entry("stage:tests", "running", "Check started."),
    entry("stage:tests", "failed", [
      { name: "unit", status: "passed", exitCode: 0, durationMs: 1234 },
      { name: "e2e", status: "failed", exitCode: 1, durationMs: 61000, reason: "assert", output: { text: "not ok 1\r\nBearer secret", truncated: true } },
      { name: "lint", status: "skipped", reason: "対象外" },
      { name: "odd", status: "weird", exitCode: null },
      { status: "passed", output: { text: "ok" } },
      "skip me",
    ]),
    entry("stage:security", "passed", { status: "passed", totalFindings: 2, failOnSeverity: "high", findings: [{ rule: "xss", severity: "medium", file: "web/a.tsx", line: 9 }, { rule: "sqli" }, { severity: "low" }] }),
    entry("stage:leakage", "skipped", "Reused from an equivalent completed review stage."),
    entry("stage:review", "passed", {
      reviewer: "codex:sol",
      plan: { source: "advised", advisor: "planner-1", advisorError: "timeout", changeProfile: { kinds: ["code", "test"], changedFiles: 3, changedLines: 120, runtimeSurfaces: [] },
        review: { label: "標準レビュー", tier: "std" }, stages: [{ id: "tests", run: true, reason: "コードの変更" }, { id: "security", run: false, reason: "対象なし" }, { id: "x" }, {}],
        testSelection: { skipped: [{ name: "slow-e2e", reason: "範囲外" }, { name: "other" }, {}] } },
      reviewerOutput,
    }),
    entry("stage:custom", "passed", { anything: true }),
    entry("stage:security", "skipped", { status: "skipped", reason: "対象外" }),
    entry("stage:review", "failed", "[redacted: secret]"),
    entry("note", "passed", "メモの本文", { label: "  " }),
    entry("note2", "failed", { a: 1 }, { label: "補足" }),
    entry("big", "passed", longText, { label: "大きな記録" }),
    entry("final", "passed", {
      conclusion: "success", reviewer: "codex:sol", anatomiaGate: { status: "passed", message: "問題なし" },
      security: { status: "failed", totalFindings: 1, reason: "閾値超過" }, reusedStages: ["review", "tests"],
      reasons: [], advisories: ["小さな所見", ""], ci: [{ name: "unit", status: "passed", exitCode: 0 }], reviewerOutput,
    }, { at: "2026-12-31T23:59:59.999+09:00" }),
  ],
};
function rawPr(over = {}) {
  return {
    id: "local-pr-42", repository: "LUDIARS/Concordia", number: 42, title: "審査レポート", status: "open",
    headRef: "feat/report", headSha: SHA("a"), reviewedHeadSha: SHA("a"), checkStatus: "test_ok", sessionId: null,
    author: "neco", baseRef: "main", body: "PR の本文\n二行目 password=hunter2",
    decision: { state: "auto_ok", label: "自動マージ可", mergeable: true, blockers: [], riskScore: 12, riskThreshold: 30, riskBandLabel: "low", runtimeVerificationRequired: false },
    ci: [{ name: "unit", status: "passed", exitCode: 0, durationMs: 1234 }, { name: "lint", status: "skipped", reason: "対象外" }],
    security: { status: "passed" },
    mergeRisk: { score: 12, factors: [{ code: "size", points: 5, detail: "差分が大きい" }, { code: "neg", points: -2, detail: "テストあり" }] },
    runtimeVerification: { required: true, score: 40, evidence: ["e2e"], factors: [{ code: "ui", points: 40, detail: "画面の変更" }] },
    autoMerge: null,
    reviewReport: richReport,
    ...over,
  };
}
const cases = [
  rawPr(),
  rawPr({ id: "local-pr-43", number: 43, title: "旧い Revisor", checkStatus: "failed", reviewReport: null, body: null, baseRef: null,
    decision: { state: "failed", label: "審査失敗", mergeable: false, blockers: ["テストが落ちた"], riskScore: null, riskThreshold: null, riskBandLabel: null, runtimeVerificationRequired: true },
    ci: [{ name: "unit", status: "failed", exitCode: 1, reason: "assert", output: { text: "not ok", truncated: false } }, { name: "e2e", status: "passed", exitCode: 0 }],
    mergeRisk: undefined, runtimeVerification: undefined, autoMerge: { merged: false, reason: "閾値超過" }, error: "worker crashed" }),
  rawPr({ id: "local-pr-44", number: 44, title: "判断待ち", checkStatus: "action_required", security: undefined, ci: [],
    decision: { state: "needs_human", label: "人間の判断が必要", mergeable: false, blockers: ["UI の確認"], riskScore: 57, riskThreshold: null, riskBandLabel: null, runtimeVerificationRequired: true },
    mergeRisk: { score: 57 }, autoMerge: { merged: true, reason: "" },
    reviewReport: { version: 1, attemptId: "attempt-9", headSha: SHA("a"), entries: [
      entry("review-start", "running", "Review queued."), entry("review-start", "running", "独自の開始文"), entry("review-start", "running", "{\"x\":1}"),
      entry("final", "failed", "worker exploded"), entry("final", "action_required", { conclusion: "action_required", reasons: ["人の確認"], reviewer: "skipped" }),
      entry("final", "weird", "{broken"), entry("final", "passed", { conclusion: "other" }),
    ] } }),
  rawPr({ id: "local-pr-45", repository: "LUDIARS/Revisor", number: 45, title: "記録なし", checkStatus: "queued", decision: undefined, ci: [], security: null, reviewReport: null, mergeRisk: undefined, runtimeVerification: undefined }),
];
function fakeFetch(routes) {
  return async (url) => {
    const path = url.replace(/^http:\/\/127\.0\.0\.1:\d+/, "");
    const route = routes[path];
    if (route === undefined) return { ok: false, status: 404, json: async () => ({ error: "not_found" }) };
    return { ok: true, status: 200, json: async () => JSON.parse(JSON.stringify(route)) };
  };
}
const OPEN = "/v1/local-prs?state=open";
const client = new RevisorTestWorkflowClient({
  excubitor: { findService: async () => ({ code: "revisor", port: 4100, state: "running" }) }, token: "tok",
  fetchImpl: fakeFetch({ [OPEN]: { pullRequests: cases }, "/v1/repositories": repositoriesBody }), readCacheTtlMs: 0,
});
const candidates = buildTestForumCandidates(await client.listOpenLocalPrs());
out.document_source = { pullRequests: plain(cases), repositories: plain(repositoriesBody) };
out.documents = candidates.map((candidate) => {
  const documents = reviewDocuments(candidate);
  return { pr: candidate.prNumber, documents: plain(documents), messages: plain(reportMessages(documents)) };
});

// ---- 受領の照合 ----
const msg = (key, content, attachment, legacyKeys = []) => ({ key, legacyKeys, content, ...(attachment ? { attachment } : {}) });
const MESSAGES = [
  msg("k1", "**一**\n本文1", null, ["L1"]), msg("k2", "**二**\n本文2", null, ["L2a", "L2b"]), msg("k3", "**三**\nプレビュー", { name: "r.txt", text: "全文😀" }, ["L3"]),
  msg("k4", "**四**\n本文4", null, []),
];
const post = (id, createdAtMs, content, attachments = [], legacyReceiptKey = null) => ({ id, createdAtMs, content, attachments, legacyReceiptKey });
const att = (name, text, size) => ({ name, text, size: size ?? Buffer.byteLength(text, "utf8") });
const T0 = 1_800_000_000_000;
out.receipt_window = [
  { receipts: [], legacyImported: false }, { receipts: [], legacyImported: true },
  { receipts: [{ key: "a", state: "delivered", messageId: "1", attemptedAtMs: 5 }], legacyImported: true },
  { receipts: [{ key: "a", state: "pending", messageId: null, attemptedAtMs: T0 }, { key: "b", state: "pending", messageId: null, attemptedAtMs: T0 - 1000 }], legacyImported: true },
  { receipts: [{ key: "a", state: "pending", messageId: null, attemptedAtMs: 1000 }], legacyImported: true },
].map((input) => ({ ...input, window: receiptHistoryWindow(input.receipts, input.legacyImported) }));
const settleScenarios = [
  { name: "legacy-import", legacyImported: false, receipts: [{ key: "k4", state: "delivered", messageId: "m9", attemptedAtMs: T0 }],
    history: [post("p1", T0, "旧1", [], "L1"), post("p2", T0, "旧2", [], "L2a"), post("p3", T0, "旧3", [], "L3"), post("p4", T0, "x", [], "L2b")] },
  { name: "legacy-partial", legacyImported: false, receipts: [], history: [post("p1", T0, "x", [], "L2a")] },
  { name: "no-history", legacyImported: true, receipts: [{ key: "k1", state: "delivered", messageId: "m1", attemptedAtMs: T0 }], history: null },
  { name: "pending-match", legacyImported: true, receipts: [{ key: "k1", state: "pending", messageId: null, attemptedAtMs: T0 }, { key: "k3", state: "pending", messageId: null, attemptedAtMs: T0 }],
    history: [post("p1", T0 + 10, "  **一**\n本文1  "), post("p3", T0 + 20, "**三**\nプレビュー", [att("r.txt", "全文😀")])] },
  { name: "pending-attachment-differs", legacyImported: true, receipts: [{ key: "k3", state: "pending", messageId: null, attemptedAtMs: T0 }],
    history: [post("p3", T0, "**三**\nプレビュー", [att("r.txt", "全文😁")]), post("p4", T0, "**三**\nプレビュー", [att("r.txt", "全文😀", 3)]),
      post("p5", T0, "**三**\nプレビュー", [att("x.txt", "全文😀")]), post("p6", T0, "**三**\nプレビュー", [att("r.txt", "全文😀"), att("r.txt", "全文😀")]), post("p7", T0, "**三**\nプレビュー")] },
  { name: "pending-too-old", legacyImported: true, receipts: [{ key: "k1", state: "pending", messageId: null, attemptedAtMs: T0 }],
    history: [post("p1", T0 - 120_001, "**一**\n本文1"), post("p2", T0 - 120_000, "**一**\n本文1")] },
  { name: "claimed-post", legacyImported: true, receipts: [{ key: "k4", state: "delivered", messageId: "p1", attemptedAtMs: T0 }, { key: "k1", state: "pending", messageId: null, attemptedAtMs: T0 }],
    history: [post("p1", T0, "**一**\n本文1"), post("p2", T0, "**一**\n本文1")] },
  { name: "pending-unknown-key", legacyImported: true, receipts: [{ key: "zz", state: "pending", messageId: null, attemptedAtMs: T0 }], history: [post("p1", T0, "**一**\n本文1")] },
  { name: "attachment-read-fails", legacyImported: true, receipts: [{ key: "k3", state: "pending", messageId: null, attemptedAtMs: T0 }],
    history: [post("p3", T0, "**三**\nプレビュー", [{ ...att("r.txt", "全文😀"), fail: true }])] },
];
out.settle = [];
for (const scenario of settleScenarios) {
  const ledgerLog = [];
  const ledger = {
    list: () => scenario.receipts, legacyImported: () => scenario.legacyImported,
    importLegacy: (keys) => { ledgerLog.push(["importLegacy", [...keys]]); },
    markPending: (key, at) => { ledgerLog.push(["markPending", key, at]); },
    markDelivered: (key, id) => { ledgerLog.push(["markDelivered", key, id]); },
    forget: (key) => { ledgerLog.push(["forget", key]); },
  };
  const history = scenario.history?.map((p) => ({ ...p, attachments: p.attachments.map((a) => ({ name: a.name, size: a.size, readText: async () => { if (a.fail) throw new Error("read failed"); return a.text; } })) })) ?? null;
  let result;
  try { result = { delivered: [...await settleReceipts({ messages: MESSAGES, receipts: scenario.receipts, legacyImported: scenario.legacyImported, history, ledger })].sort() }; } catch (e) { result = { error: errorOf(e) }; }
  out.settle.push({ ...scenario, ledger: ledgerLog, ...result });
}
out.settle_messages = MESSAGES;

// ---- 受領の台帳 (表の上で) ----
{
  const raw = freshDb();
  let now = T0;
  const repo = makeDiscordReviewReportReceiptsRepo(dbPort(raw), "", () => now);
  const steps = [];
  const step = async (op, run) => { const value = await run(); steps.push({ op, value: plain(value) ?? null }); };
  await step("list-empty", () => repo.list("t1"));
  await step("imported-empty", () => repo.hasImportedLegacyReceipts("t1"));
  await step("import", () => repo.importLegacyReceipts("t1", ["a", "b"]));
  await step("imported", () => repo.hasImportedLegacyReceipts("t1"));
  await step("import-again", () => repo.importLegacyReceipts("t1", ["c"]));
  now += 5;
  await step("pending-c", () => repo.markPending("t1", "c", T0 + 1));
  await step("pending-a", () => repo.markPending("t1", "a", T0 + 2));
  await step("pending-c-again", () => repo.markPending("t1", "c", T0 + 3));
  await step("delivered-c", () => repo.markDelivered("t1", "c", "m-c"));
  await step("delivered-a-null", () => repo.markDelivered("t1", "a", null));
  await step("pending-d", () => repo.markPending("t1", "d", T0 + 4));
  await step("forget-d", () => repo.forgetPending("t1", "d"));
  await step("forget-c", () => repo.forgetPending("t1", "c"));
  await step("pending-other-thread", () => repo.markPending("t2", "x", T0 + 9));
  await step("list-t1", () => repo.list("t1"));
  await step("list-t2", () => repo.list("t2"));
  out.receipt_repo = { steps, rows: raw.prepare("SELECT * FROM discord_review_report_receipts ORDER BY thread_id, report_key").all().map((r) => ({ ...r })),
    threads: raw.prepare("SELECT * FROM discord_review_report_threads ORDER BY thread_id").all().map((r) => ({ ...r })) };
}

// ---- スレッドへの配送 (偽のスレッド) ----
class Collection extends Map {
  last() { return [...this.values()].at(-1); }
}
function fakeThread({ botId = "900", pages = [], sendFails = false } = {}) {
  const log = [];
  let nextId = 5000;
  return {
    log,
    thread: {
      id: "777",
      client: { user: botId ? { id: botId } : null },
      messages: {
        fetch: async (options) => {
          log.push(["messages.fetch", plain(options)]);
          const page = pages.shift() ?? [];
          return new Collection(page.map((m) => [m.id, {
            id: m.id, createdTimestamp: m.at, content: m.content ?? "", author: { id: m.author ?? botId },
            attachments: new Collection((m.attachments ?? []).map((a, i) => [String(i), { name: a.name, size: a.size ?? Buffer.byteLength(a.text, "utf8"), url: `https://cdn.example/${m.id}/${i}` }])),
            embeds: (m.footers ?? []).map((text) => ({ footer: { text } })),
          }]));
        },
      },
      send: async (payload) => {
        if (sendFails) throw new Error("send failed");
        const id = String(nextId++);
        log.push(["send", { content: payload.content, allowedMentions: plain(payload.allowedMentions), nonce: payload.nonce, enforceNonce: payload.enforceNonce,
          files: (payload.files ?? []).map((f) => ({ name: f.name, text: f.text })), id }]);
        return { id };
      },
    },
  };
}
const attachmentTexts = new Map();
globalThis.fetch = async (url) => {
  const text = attachmentTexts.get(url);
  return text === undefined ? { ok: false, status: 404, text: async () => "" } : { ok: true, status: 200, text: async () => text };
};
const smallDocs = [
  { key: "doc-a", legacyMessageKeys: ["L-a"], title: "PR 本文", text: "短い本文", fileStem: "pr-body" },
  { key: "doc-b", legacyMessageKeys: [], title: "長い\n記録", text: `${"あ".repeat(1600)}`, fileStem: "review-big" },
];
const smallMessages = reportMessages(smallDocs);
out.deliver_messages = plain(smallMessages);
out.deliver = [];
for (const scenario of [
  { name: "fresh-thread", pages: [[]], seed: [] },
  { name: "imported-all-delivered", imported: true, seed: [[smallMessages[0].key, "delivered", "m0"], [smallMessages[1].key, "delivered", "m1"]], pages: [] },
  { name: "imported-one-delivered", imported: true, seed: [[smallMessages[0].key, "delivered", "m0"]], pages: [] },
  { name: "legacy-footer", pages: [[{ id: "300", at: 10, footers: ["Revisor report • " + "f".repeat(64)] }, { id: "299", at: 9, author: "1", content: "人の投稿" }]], seed: [], legacyFooter: true },
  { name: "pending-recovered", imported: true, seed: [[smallMessages[1].key, "pending", null, T0]],
    pages: [[{ id: "410", at: T0 + 5, content: smallMessages[1].content, attachments: [{ name: smallMessages[1].attachment.name, text: smallMessages[1].attachment.text }] }]] },
  { name: "pending-lost", imported: true, seed: [[smallMessages[0].key, "pending", null, T0]], pages: [[{ id: "411", at: T0 + 5, content: "別の本文" }]] },
  { name: "paging", pages: [Array.from({ length: 100 }, (_, i) => ({ id: String(1000 - i), at: 1000 - i })), [{ id: "800", at: 1 }]], seed: [] },
  { name: "no-bot", botId: null, pages: [], seed: [] },
  { name: "history-stuck", pages: [Array.from({ length: 100 }, () => ({ id: "5", at: 5 })), Array.from({ length: 100 }, () => ({ id: "5", at: 5 }))], seed: [] },
  { name: "send-fails", pages: [[]], seed: [], sendFails: true },
]) {
  const raw = freshDb();
  const repo = makeDiscordReviewReportReceiptsRepo(dbPort(raw), "", () => T0 + 100);
  if (scenario.imported) await repo.importLegacyReceipts("777", []);
  for (const [key, state, messageId, at] of scenario.seed) {
    raw.prepare("INSERT INTO discord_review_report_receipts (scope, thread_id, report_key, state, message_id, attempted_at) VALUES ('', '777', ?, ?, ?, ?)").run(key, state, messageId, at ?? T0);
  }
  const docs = scenario.legacyFooter ? [{ ...smallDocs[0], legacyMessageKeys: ["f".repeat(64)] }, smallDocs[1]] : smallDocs;
  attachmentTexts.clear();
  for (const page of scenario.pages) for (const m of page) (m.attachments ?? []).forEach((a, i) => attachmentTexts.set(`https://cdn.example/${m.id}/${i}`, a.text));
  const fake = fakeThread({ botId: scenario.botId === undefined ? "900" : scenario.botId, pages: scenario.pages.map((p) => [...p]), sendFails: scenario.sendFails });
  let result = { ok: true };
  try { await postReviewDocuments(fake.thread, docs, repo, () => T0 + 50); } catch (e) { result = { error: errorOf(e) }; }
  out.deliver.push({ name: scenario.name, imported: !!scenario.imported, seed: scenario.seed, pages: scenario.pages, botId: scenario.botId === undefined ? "900" : scenario.botId,
    sendFails: !!scenario.sendFails, legacyFooter: !!scenario.legacyFooter, ...result, log: fake.log,
    rows: raw.prepare("SELECT report_key, state, message_id, attempted_at FROM discord_review_report_receipts ORDER BY report_key").all().map((r) => ({ ...r })),
    threads: raw.prepare("SELECT thread_id, legacy_receipts_imported_at FROM discord_review_report_threads").all().map((r) => ({ ...r })) });
}

// ---- マージの操作 ----
out.merge_messages = {
  accepted: mergeMessages.MERGE_ACCEPTED_REPLY, inProgress: mergeMessages.MERGE_IN_PROGRESS_REPLY,
  unknownDetail: ["timeout", "unreachable", "unknown", "conflict"].map((r) => ({ r, text: mergeMessages.mergeUnknownDetail(r) })),
  succeeded: ["merged", "already_merged", "confirmed"].map((how) => ({ how, text: mergeMessages.mergeSucceededNotice(42, "111", how) })),
  failed: mergeMessages.mergeFailedNotice(42, "111", "理由の文"), unknown: mergeMessages.mergeUnknownNotice(42, "111", "理由の文"),
};
out.control_ids = ["test:merge:12", "test:start:1", "test:merge:0", "test:merge:01", "test:merge:1e3", "test:merge:-1", "test:merge: 1", "test:merge:9007199254740992",
  "test:provider:3", "ctrl:merge:1", "test:merge:1:2", "test:merge:", "test:merge:9007199254740991"].map((id) => ({ id, parsed: controls.parseTestControlId(id) }));

const surfaceSeed = (raw, over = {}) => {
  const row = { scope: "", repo_origin: "LUDIARS/Concordia", pr_number: 42, head_sha: SHA("a"), thread_id: "777", status: "open", created_at: 1, run_state: "candidate",
    controls_message_id: "600", check_status: "test_ok", session_id: null, local_pr_id: null, ...over };
  raw.prepare(`INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at, run_state, controls_message_id, check_status, session_id, local_pr_id)
    VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`).run(row.scope, row.repo_origin, row.pr_number, row.head_sha, row.thread_id, row.status, row.created_at, row.run_state,
    row.controls_message_id, row.check_status, row.session_id, row.local_pr_id);
  return Number(raw.prepare("SELECT last_insert_rowid() AS id").get().id);
};
const payloadToken = (payload) => {
  if (payload && typeof payload.content === "string" && payload.content.startsWith("**実行設定**")) return "controls";
  if (payload && Array.isArray(payload.components) && payload.components.length === 0) return "clear";
  if (payload && Array.isArray(payload.components) && payload.components.length === 1) return "merge_button";
  return "other";
};
const mergeError = (spec) => new RevisorMergeError("merge failed", spec);
out.merge = [];
for (const scenario of [
  { name: "closed-surface", seed: { status: "closed" } },
  { name: "not-test-ok", seed: { check_status: "failed" } },
  { name: "already-merged-state", seed: { run_state: "merged" } },
  { name: "merging-state", seed: { run_state: "merging" } },
  { name: "starting-state", seed: { run_state: "starting" } },
  { name: "not-allowed", allowed: false },
  { name: "claim-lost", claimRace: true },
  { name: "ack-fails", updateFails: true },
  { name: "list-fails", listFails: true },
  { name: "target-missing", prs: [{ id: "other", repository: "LUDIARS/Concordia", number: 7, status: "open" }] },
  { name: "already-merged", prs: [{ id: "lp-1", repository: "LUDIARS/Concordia", number: 42, status: "merged" }] },
  { name: "not-open", prs: [{ id: "lp-1", repository: "LUDIARS/Concordia", number: 42, status: "closed" }] },
  { name: "merged-from-controls" },
  { name: "merged-from-notice", pressed: "notice" },
  { name: "merged-local-pr-id", seed: { local_pr_id: "lp-9" }, prs: [{ id: "lp-9", repository: "LUDIARS/Other", number: 1, status: "open" }] },
  { name: "conflict", mergeFails: mergeError({ status: 409, revisorError: "merge conflict detected" }) },
  { name: "conflict-from-notice", pressed: "notice", mergeFails: mergeError({ status: 409, revisorError: "Gate not passed" }) },
  { name: "unauthorized", mergeFails: mergeError({ status: 403 }) },
  { name: "already-merged-409", mergeFails: mergeError({ status: 409, revisorError: "already merged" }) },
  { name: "timeout-confirmed", mergeFails: mergeError({ timedOut: true }), after: "merged" },
  { name: "timeout-unknown", mergeFails: mergeError({ timedOut: true }) },
  { name: "unreachable-unknown", mergeFails: mergeError({}), afterFails: true },
  { name: "plain-error", mergeFails: new Error("boom") },
  { name: "ui-fails", uiFails: true },
  { name: "no-controls-message", seed: { controls_message_id: null }, pressed: "notice" },
  { name: "testing-state", seed: { run_state: "testing", session_id: "s-1" }, mergeFails: mergeError({ status: 409, revisorError: "not open" }) },
]) {
  const raw = freshDb();
  const surfaces = makeDiscordTestSurfacesRepo(dbPort(raw), "");
  const id = surfaceSeed(raw, scenario.seed);
  const row = (await surfaces.findOpen(id)) ?? (await dbPort(raw).query("SELECT * FROM discord_test_surfaces WHERE id = ?", [id]))[0];
  const surface = scenario.seed?.status === "closed" ? null : row;
  const log = [];
  const prs = scenario.prs ?? [{ id: "lp-1", repository: "LUDIARS/Concordia", number: 42, status: "open" }];
  let merged = false;
  const revisor = {
    listLocalPrs: async () => { log.push(["revisor.list"]); if (scenario.listFails) throw new Error("down"); return prs; },
    getLocalPr: async (prId) => {
      log.push(["revisor.get", prId]);
      if (scenario.afterFails) throw new Error("down");
      const pr = prs.find((p) => p.id === prId);
      return pr ? { ...pr, status: scenario.after ?? (merged ? "merged" : pr.status) } : null;
    },
    mergeLocalPr: async (prId) => { log.push(["revisor.merge", prId]); if (scenario.mergeFails) throw scenario.mergeFails; merged = true; },
  };
  if (scenario.claimRace) raw.prepare("UPDATE discord_test_surfaces SET run_state = 'merging' WHERE id = ?").run(id);
  const interaction = {
    user: { id: "111" },
    message: { id: scenario.pressed === "notice" ? "601" : (row.controls_message_id ?? "601") },
    guild: null,
    reply: async (p) => { log.push(["reply", p.content, p.ephemeral]); },
    update: async (p) => { log.push(["update", payloadToken(p)]); if (scenario.updateFails) throw new Error("ack failed"); },
    followUp: async (p) => { log.push(["followUp", p.content, p.ephemeral]); },
    editReply: async (p) => { log.push(["editReply", payloadToken(p)]); },
  };
  const ui = {
    refreshControls: async (s) => { log.push(["ui.refreshControls", s.run_state]); if (scenario.uiFails) throw new Error("ui down"); },
    postNotice: async (s, content) => { log.push(["ui.postNotice", s.run_state, content]); if (scenario.uiFails) throw new Error("ui down"); },
  };
  const warns = [];
  const infos = [];
  await mergeTest(interaction, surface, {
    surfaces, revisor, surfaceUi: ui, isMergeUserAllowed: () => scenario.allowed !== false,
    log: { info: (m) => infos.push(m), warn: (m) => warns.push(m) },
  });
  const final = raw.prepare("SELECT run_state, local_pr_id, status FROM discord_test_surfaces WHERE id = ?").get(id);
  out.merge.push({ name: scenario.name, seed: scenario.seed ?? {}, id, pressedMessageId: interaction.message.id, allowed: scenario.allowed !== false, claimRace: !!scenario.claimRace,
    updateFails: !!scenario.updateFails, listFails: !!scenario.listFails, uiFails: !!scenario.uiFails, prs, after: scenario.after ?? null, afterFails: !!scenario.afterFails,
    mergeFails: scenario.mergeFails ? (scenario.mergeFails instanceof RevisorMergeError
      ? { kind: "revisor", status: scenario.mergeFails.status, timedOut: scenario.mergeFails.timedOut, revisorError: scenario.mergeFails.revisorError ?? null }
      : { kind: "plain" }) : null,
    log, warns, infos, final: { ...final } });
}

// ---- 突き合わせのレポート・操作面の呼び順 ----
out.reconcile = [];
{
  const testOk = candidates.find((c) => c.prNumber === 42);
  const failed = candidates.find((c) => c.prNumber === 43);
  const terminalDetail = (await client.listOpenLocalPrs()).find((p) => p.number === 44).detail;
  for (const scenario of [
    { name: "create-test-ok", candidates: [testOk], seed: [] },
    { name: "create-failed", candidates: [failed], seed: [] },
    { name: "update-renders-controls", candidates: [testOk], seed: [{ pr_number: 42, content_hash: "old", check_status: "running", controls_message_id: null }] },
    { name: "controls-race", candidates: [testOk], seed: [{ pr_number: 42, content_hash: testOk.contentHash, check_status: "test_ok", controls_message_id: null }], raceToMerging: true },
    { name: "report-fails", candidates: [testOk], seed: [{ pr_number: 42, content_hash: "old", check_status: "running", controls_message_id: "650" }], reportFails: true },
    { name: "terminal-final-report", candidates: [], seed: [{ pr_number: 44, content_hash: "x", check_status: "action_required", controls_message_id: null }],
      terminals: [{ pullRequestId: "lp-44", repoOrigin: "LUDIARS/Concordia", prNumber: 44, status: "merged", reviewReportVersion: 1, mergeCommitSha: null }] },
    { name: "terminal-report-fails", candidates: [], seed: [{ pr_number: 44, content_hash: "x", check_status: "action_required", controls_message_id: null }],
      terminals: [{ pullRequestId: "lp-44", repoOrigin: "LUDIARS/Concordia", prNumber: 44, status: "closed", reviewReportVersion: 1, mergeCommitSha: null }], reportFails: true },
  ]) {
    const raw = freshDb();
    const surfaces = makeDiscordTestSurfacesRepo(dbPort(raw), "", () => 1000);
    for (const seed of scenario.seed) {
      surfaceSeed(raw, { pr_number: seed.pr_number, controls_message_id: seed.controls_message_id, check_status: seed.check_status, head_sha: SHA("a") });
      raw.prepare("UPDATE discord_test_surfaces SET content_hash = ?, repo_root_path = 'E:/Document/Ars/Concordia', head_branch = 'feat/report' WHERE pr_number = ?").run(seed.content_hash, seed.pr_number);
    }
    const log = [];
    let nextThread = 900;
    const adapter = {
      create: async (c) => { log.push(["create", c.prNumber]); return { threadId: String(nextThread++) }; },
      update: async (s, c) => { log.push(["update", s.id, c.prNumber]); },
      postReviewReport: async (s, c) => {
        log.push(["postReviewReport", s.id, c.prNumber, c.checkStatus, c.contentHash === "terminal" ? "terminal" : "candidate", reviewDocuments(c).length]);
        if (scenario.reportFails) throw new Error("report failed");
      },
      postStatusChange: async (s, c) => { log.push(["postStatusChange", s.id, s.run_state, c.checkStatus]); },
      postMerged: async (s, t) => { log.push(["postMerged", s.id, t.prNumber]); },
      close: async (s, reason) => { log.push(["close", s.id, reason]); },
      render: async (s) => {
        log.push(["render", s.id, s.run_state]);
        if (scenario.raceToMerging) raw.prepare("UPDATE discord_test_surfaces SET run_state = 'merging' WHERE id = ?").run(s.id);
        return { controlsMessageId: "700" };
      },
      refreshControls: async (s) => { log.push(["refreshControls", s.id, s.run_state]); },
      clearControls: async (s) => { log.push(["clearControls", s.id]); },
    };
    const warns = [];
    const result = await reconcileTestForum({
      candidates: scenario.candidates, terminalPullRequests: scenario.terminals ?? [], surfaces, adapter,
      getTerminalDetail: async (prId) => { log.push(["getTerminalDetail", prId]); return terminalDetail; },
      log: { info: () => undefined, warn: (m) => warns.push(m) },
    });
    out.reconcile.push({ name: scenario.name, candidatePrs: scenario.candidates.map((c) => c.prNumber), seed: scenario.seed, terminals: scenario.terminals ?? [],
      raceToMerging: !!scenario.raceToMerging, reportFails: !!scenario.reportFails, result: plain(result), log, warns,
      rows: raw.prepare("SELECT id, pr_number, status, close_reason, run_state, controls_message_id, check_status, content_hash IS NOT NULL AS hashed FROM discord_test_surfaces ORDER BY id").all().map((r) => ({ ...r })) });
  }
}

process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
