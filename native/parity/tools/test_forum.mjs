// P7i の突き合わせの期待値を TS 版で書き出す (計画の決定 45)。
//   node --experimental-transform-types --no-warnings native/parity/tools/test_forum.mjs > native/parity/fixtures/test_forum.json
// パッケージは入れない。ts-loader.mjs・zod-lite.mjs はそのまま使い、"discord.js" だけはこの道具の中で小さな代わり
// (ChannelType の数・DiscordAPIError・何でも通す builder) に差し替える (共有の仕組みは変えない)。DB は node:sqlite に TS 版の移行を全部当てる。
// 動かすのは TS 版そのもの: 状態の語・状態のタグ・秘密値の伏せ方・投稿の本文 (starter・状態の知らせ・マージ)・スレッドの名前・
// Revisor の読み取り (src/pr/revisor-test-workflow-client.ts を偽の fetch で)・候補の指紋・突き合わせ (src/discord/test-forum-reconcile.ts
// を TS 版の表の上で、記録するだけの面で)・Discord の面 (src/discord/test-forum-discord.ts を記録する偽の guild で)・閉じたスレッドの
// 一括削除・削除の受付の口。マージのボタン・操作面の描画・審査レポートは P7j、テスト・QA のセッションとメンションの解決は移さないので
// 面には渡さない (TS 版の任意の口を省いた形で動かす)。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

// "discord.js" の代わり (この道具の中だけ)。同じ URL なので道具と TS 版のファイルで同じものを見る
const DISCORD_STUB = `
export const ChannelType = { GuildText: 0, DM: 1, GuildVoice: 2, GuildCategory: 4, GuildAnnouncement: 5, AnnouncementThread: 10, PublicThread: 11, PrivateThread: 12, GuildForum: 15 };
export const ButtonStyle = { Primary: 1, Secondary: 2, Success: 3, Danger: 4, Link: 5 };
export class DiscordAPIError extends Error { constructor(code, message) { super(message); this.code = code; } }
class Builder { constructor() { this.calls = []; return new Proxy(this, { get: (t, k) => (k in t ? t[k] : (...a) => { t.calls.push([k, a]); return t.__proxy; }) }); } }
function make() { const b = new Builder(); b.__proxy = b; return b; }
export function ActionRowBuilder() { return make(); }
export function ButtonBuilder() { return make(); }
export function StringSelectMenuBuilder() { return make(); }
export function AttachmentBuilder() { return make(); }
export default {};
`;
register(`data:text/javascript,${encodeURIComponent(`
export async function resolve(specifier, context, next) {
  if (specifier === "discord.js") return { url: "concordia-test-forum:discord.js", shortCircuit: true };
  return next(specifier, context);
}
export async function load(url, context, next) {
  if (url === "concordia-test-forum:discord.js") return { format: "module", source: ${JSON.stringify(DISCORD_STUB)}, shortCircuit: true };
  return next(url, context);
}`)}`);

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
Date.now = () => NOW_MS;

const schema = await load("db/schema.ts");
const { makeDiscordTestSurfacesRepo } = await load("db/discord-test-surfaces-repo.ts");
const { RevisorTestWorkflowClient, parseLocalPrDetail } = await load("pr/revisor-test-workflow-client.ts");
const { buildTestForumCandidates, reconcileTestForum } = await load("discord/test-forum-reconcile.ts");
const { createTestForumDiscordAdapter, starterContent, statusChangeMessage, mergedMessage, checkStatusLabel } = await load("discord/test-forum-discord.ts");
const { desiredTestForumStatusTags, reconcileTestForumTagIds, TEST_FORUM_STATUS_TAG_NAMES } = await load("discord/test-forum-status-tags.ts");
const { purgeClosedTestThreads } = await load("discord/test-forum-purge.ts");
const { testForumAdminRouter } = await load("api/test-forum-admin.ts");
const { redactSecrets } = await load("shared/redact-secrets.ts");
const { ChannelType, DiscordAPIError } = await import("discord.js");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));

// ---- DB の口 (deploy_notices.mjs と同じ) ----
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
  return {
    kind: "sqlite",
    query: async (sql, params = []) => raw.prepare(sql).all(...params).map((row) => ({ ...row })),
    exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
  };
}
function freshDb() {
  const raw = new DatabaseSync(":memory:");
  schema.applyMigrations(betterSqlite(raw));
  return raw;
}

// ---- 表の形 ----
{
  const db = freshDb();
  out.schema = {
    sql: db.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = 'discord_test_surfaces'").get().sql,
    columns: db.prepare("PRAGMA table_info(discord_test_surfaces)").all().map((c) => ({ ...c })),
    indexes: db.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = 'discord_test_surfaces' AND sql IS NOT NULL ORDER BY name")
      .all().map((r) => ({ ...r })),
  };
}

// ---- 状態の語とタグ ----
out.labels = [];
for (const status of ["queued", "running", "test_ok", "failed", "action_required", "merged", "closed", "draft", ""]) {
  for (const decisionState of [null, "failed", "needs_human"]) {
    out.labels.push({ status, decisionState, label: checkStatusLabel(status, decisionState === null ? null : { decisionState }) });
  }
}
out.tags = { names: [...TEST_FORUM_STATUS_TAG_NAMES], desired: [], reconcile: [] };
for (const status of ["queued", "running", "test_ok", "failed", "action_required", "merged", "unknown"]) {
  for (const mergeable of [false, true]) out.tags.desired.push({ status, mergeable, tags: desiredTestForumStatusTags(status, mergeable) });
}
const allTags = [
  { id: "t1", name: "審査中" }, { id: "t2", name: "審査失敗" }, { id: "t3", name: "人間判断" }, { id: "t4", name: "マージOK" },
  { id: "t5", name: "テストOK" }, { id: "t9", name: "手動" },
];
for (const [available, applied, status, mergeable] of [
  [allTags, [], "test_ok", true],
  [allTags, ["t9", "t1"], "test_ok", false],
  [allTags, ["t4", "t5", "t9"], "failed", true],
  [allTags, ["t3", "t3", "t9", "zz"], "action_required", false],
  [allTags, [], "running", false],
  [allTags.filter((t) => t.name !== "審査失敗"), ["t9"], "failed", false],
  [allTags.filter((t) => t.name !== "マージOK"), [], "test_ok", true],
  [allTags.filter((t) => t.name !== "マージOK"), [], "test_ok", false],
]) {
  let result;
  try { result = { ids: reconcileTestForumTagIds(available, applied, status, mergeable) }; } catch (e) { result = { error: errorOf(e) }; }
  out.tags.reconcile.push({ available, applied, status, mergeable, ...result });
}

// ---- 秘密値の伏せ方 ----
out.redact = [];
for (const text of [
  "Bearer never-post-this token=also-never-post-this",
  "authorization: bearer\tabc.def ghi",
  "xBearer abc",
  "Bearer ",
  'config {"api_key": "sk-1234567890", "name": "x", "client-secret":"a\\"b", "Token" : "t"}',
  '{"password": "unterminated',
  '"my_access_token":"v1","refresh_token": "v2"',
  "ghp_abcdefgh123 gho-ABCDEFGH github_pat_1234567890abc xoxb-12345678 sk-short sk-12345678-- xsk-12345678",
  "sk-abcd-efgh-",
  "sk-abcdefgh_",
  "api_key=abc secret: 'x y' password = \"p q\" my-token=1 token =  ",
  "AWS_SECRET_ACCESS_KEY=abc client_secret:xyz passwordless=1",
  "--token abc --api-key \"x y\" --password  'p' --secret\nv --tokenx y",
  "run --access_token=abc --client-secret  zzz",
  "日本語 token=値　次 Bearer　全角",
  "no secrets here",
  "-token=abc _token=abc a.token=b",
  "sk-abcdefghé",
  "toKEN:\n\nvalue",
  "token=",
]) out.redact.push({ text, redacted: redactSecrets(text) });

// ---- Revisor の行 (台本で使う元) ----
const SHA = (c) => c.repeat(40);
const repositoriesBody = {
  repositories: [
    { repository: "LUDIARS/Concordia", rootPath: "E:/Document/Ars/Concordia" },
    { repository: "LUDIARS/Revisor", rootPath: "/srv/ludiars/Revisor" },
    { repository: "LUDIARS/NoRoot", rootPath: "" },
    { repository: 5, rootPath: "/x" },
  ],
};
const reviewReport = (headSha, entries = 2) => ({
  version: 1, attemptId: "attempt-1", headSha,
  entries: Array.from({ length: entries }, (_, i) => ({
    id: `e${i}`, kind: i === 0 ? "review-start" : "stage", label: `記録 ${i}`, status: i === 0 ? "running" : "passed",
    at: `2026-12-14T0${i}:00:00.000Z`, content: `内容 ${i}`,
  })),
});
function rawPr(over = {}) {
  return {
    id: "local-pr-42", repository: "LUDIARS/Concordia", number: 42, title: "Test Forum", status: "open",
    headRef: "feat/test-forum", headSha: SHA("a"), reviewedHeadSha: SHA("a"), checkStatus: "test_ok", sessionId: "sess-1",
    author: "neco", baseRef: "main", body: "PR の本文",
    decision: { state: "auto_ok", label: "自動マージ可", mergeable: true, blockers: [], riskScore: 12, riskThreshold: 30, riskBandLabel: "low", runtimeVerificationRequired: false },
    ci: [
      { name: "unit", status: "passed", exitCode: 0, durationMs: 1234 },
      { name: "lint", status: "skipped", reason: "対象外" },
      { name: "e2e", status: "passed", exitCode: 0, durationMs: 5000.5 },
    ],
    security: { status: "passed" },
    mergeRisk: { score: 12, factors: [{ code: "size", points: 5, detail: "差分が大きい" }, { points: 3, detail: "code なし" }, { code: "bad" }] },
    runtimeVerification: { required: false, score: 0.25, evidence: ["e2e", 5], factors: [] },
    autoMerge: null,
    reviewReport: reviewReport(SHA("a")),
    ...over,
  };
}
const failedPr = (over = {}) => rawPr({
  id: "local-pr-43", number: 43, title: "壊れた変更 @everyone", headRef: "fix/broken", headSha: SHA("b"), checkStatus: "failed", sessionId: null,
  decision: { state: "failed", label: "審査失敗", mergeable: false, blockers: ["テストが落ちた", "x".repeat(300)], riskScore: 61.5, riskThreshold: 30, riskBandLabel: "high", runtimeVerificationRequired: true },
  ci: [
    { name: "unit", status: "failed", exitCode: 1, reason: "assertion failed token=abc", output: { text: "not ok 4\nBearer secret-value", truncated: true } },
    { name: "lint", status: "failed", exitCode: null, output: { text: "warn" } },
    { name: "a", status: "failed" }, { name: "b", status: "failed", reason: "" }, { status: "failed" },
  ],
  error: "worker crashed: password=hunter2",
  security: { status: "failed" },
  autoMerge: { merged: false, reason: "閾値超過" },
  reviewReport: null,
  ...over,
});
const humanPr = (over = {}) => rawPr({
  id: "local-pr-44", number: 44, title: "判断が要る", headRef: "feat/human", headSha: SHA("c"), checkStatus: "action_required", sessionId: "sess-2",
  decision: { state: "needs_human", label: "人間の判断が必要", mergeable: true, blockers: Array.from({ length: 10 }, (_, i) => `判断 ${i} ${"長".repeat(i * 30)}`), riskScore: 57, riskThreshold: null, riskBandLabel: null, runtimeVerificationRequired: true },
  ci: undefined, security: undefined, mergeRisk: undefined, runtimeVerification: { required: "yes" }, autoMerge: { merged: true, reason: 7 },
  reviewReport: undefined, body: "",
  ...over,
});
const queuedPr = (over = {}) => rawPr({
  id: "local-pr-45", repository: "LUDIARS/Revisor", number: 45, title: "  待ち\t\tの  PR  ", headRef: "feat/queued", headSha: SHA("d"), reviewedHeadSha: null,
  checkStatus: "queued", decision: undefined, ci: [], security: null, reviewReport: null, ...over,
});

// ---- Revisor の読み取り ----
function fakeFetch(routes, log) {
  return async (url, init) => {
    const path = url.replace(/^http:\/\/127\.0\.0\.1:\d+/, "");
    log?.push({ url, authorization: init?.headers?.authorization ?? null, actor: init?.headers?.["x-concordia-actor"] ?? null });
    const route = routes[path];
    if (route === undefined) return { ok: false, status: 404, json: async () => ({ error: "not_found" }) };
    if (route instanceof Error) throw route;
    if (route.status && route.status >= 400) return { ok: false, status: route.status, json: async () => route.body ?? null };
    if (route.text !== undefined) return { ok: true, status: 200, json: async () => { throw new SyntaxError("bad json"); } };
    return { ok: true, status: 200, json: async () => JSON.parse(JSON.stringify(route)) };
  };
}
const OPEN = "/v1/local-prs?state=open";
const TERMINAL = "/v1/local-prs?view=summary";
function client(routes, { token, service, log } = {}) {
  return new RevisorTestWorkflowClient({
    excubitor: { findService: async () => { if (service instanceof Error) throw service; return service === undefined ? { code: "revisor", port: 4100, state: "running" } : service; } },
    token, fetchImpl: fakeFetch(routes, log), readCacheTtlMs: 0,
  });
}
const openPrJson = (prs) => plain(prs);
out.client = [];
const clientCases = [
  ["open-mixed", { [OPEN]: { pullRequests: [rawPr(), failedPr(), humanPr(), queuedPr(),
    rawPr({ id: "", number: 1 }), rawPr({ status: "closed", number: 2 }), rawPr({ number: 3.5 }), rawPr({ number: "4" }), rawPr({ title: 5, number: 5 }),
    rawPr({ headRef: " ", number: 6 }), rawPr({ checkStatus: "", number: 7 }), rawPr({ repository: "LUDIARS/NoRoot", number: 8 }),
    rawPr({ repository: "LUDIARS/Unknown", number: 9 }), null, 7, rawPr({ number: 0, id: "zero" }), rawPr({ number: -3, id: "neg", sessionId: " " })] }, "/v1/repositories": repositoriesBody }, { token: "tok-1" }],
  ["open-empty-token", { [OPEN]: { pullRequests: [] }, "/v1/repositories": repositoriesBody }, { token: () => "" }],
  ["open-bad-list", { [OPEN]: { items: [] }, "/v1/repositories": repositoriesBody }, {}],
  ["open-bad-repos", { [OPEN]: { pullRequests: [] }, "/v1/repositories": { repositories: {} } }, {}],
  ["open-500", { [OPEN]: { status: 500, body: { error: "boom" } }, "/v1/repositories": repositoriesBody }, {}],
  ["open-503-noerror", { [OPEN]: { status: 503, body: { error: 5 } }, "/v1/repositories": repositoriesBody }, {}],
  ["open-unreachable", { [OPEN]: new TypeError("fetch failed"), "/v1/repositories": repositoriesBody }, {}],
  ["open-bad-json", { [OPEN]: { text: "x" }, "/v1/repositories": repositoriesBody }, {}],
  ["open-no-port", { [OPEN]: { pullRequests: [] }, "/v1/repositories": repositoriesBody }, { service: null }],
  ["open-bad-report", { [OPEN]: { pullRequests: [rawPr({ reviewReport: { version: 2 } })] }, "/v1/repositories": repositoriesBody }, {}],
  ["open-bad-entry", { [OPEN]: { pullRequests: [rawPr({ reviewReport: { ...reviewReport(SHA("a")), entries: [{ id: "x", kind: "k", label: "l", status: "s", at: "not a date", content: "" }] } })] }, "/v1/repositories": repositoriesBody }, {}],
  ["open-report-not-object", { [OPEN]: { pullRequests: [rawPr({ reviewReport: "v1" })] }, "/v1/repositories": repositoriesBody }, {}],
];
for (const [name, routes, options] of clientCases) {
  const log = [];
  let result;
  try { result = { prs: openPrJson(await client(routes, { ...options, log }).listOpenLocalPrs()) }; } catch (e) { result = { error: errorOf(e) }; }
  out.client.push({ name, kind: "open", routes: plain(routes), token: typeof options.token === "function" ? options.token() : options.token ?? null, service: options.service === undefined ? "default" : options.service, ...result, requests: log.sort((a, b) => a.url.localeCompare(b.url)) });
}
const terminalCases = [
  ["terminal-mixed", { [TERMINAL]: { pullRequests: [
    { id: "local-pr-50", repository: "LUDIARS/Concordia", number: 50, status: "merged", mergeCommitSha: SHA("e"), reviewReportVersion: 1 },
    { id: "", repository: "LUDIARS/Concordia", number: 51, status: "closed", mergeCommitSha: "nothex", reviewReportVersion: 2 },
    { repository: "LUDIARS/Concordia", number: 52, status: "merged", mergeCommitSha: ` ${"F".repeat(64)} ` },
    { repository: "LUDIARS/Concordia", number: 53, status: "open" },
    { repository: "LUDIARS/Concordia", number: 0, status: "merged" },
    { repository: " ", number: 54, status: "merged" },
    { repository: "LUDIARS/Concordia", number: 55.5, status: "merged" },
    null,
  ] } }],
  ["terminal-bad", { [TERMINAL]: { pullRequests: "x" } }],
  ["terminal-404", {}],
];
for (const [name, routes] of terminalCases) {
  let result;
  try { result = { prs: plain(await client(routes).listTerminalLocalPrs()) }; } catch (e) { result = { error: errorOf(e) }; }
  out.client.push({ name, kind: "terminal", routes: plain(routes), ...result });
}
const detailCases = [
  ["detail-ok", { "/v1/local-prs/local-pr-50": { pullRequest: rawPr({ id: "local-pr-50", number: 50, status: "merged" }) } }, "local-pr-50"],
  ["detail-encoded", { "/v1/local-prs/a%2Fb%20c": { pullRequest: { title: "only title" } } }, "a/b c"],
  ["detail-missing", { "/v1/local-prs/x": { other: 1 } }, "x"],
  ["detail-array", { "/v1/local-prs/x": { pullRequest: [] } }, "x"],
  ["detail-500", { "/v1/local-prs/x": { status: 500 } }, "x"],
];
for (const [name, routes, id] of detailCases) {
  let result;
  try { result = { detail: plain(await client(routes).getProductDetail(id)) }; } catch (e) { result = { error: errorOf(e) }; }
  out.client.push({ name, kind: "detail", id, routes: plain(routes), ...result });
}
{
  // Excubitor の失敗
  let result;
  try { await client({}, { service: new Error("connect ECONNREFUSED") }).listTerminalLocalPrs(); } catch (e) { result = errorOf(e); }
  out.client.push({ name: "excubitor-failure", kind: "terminal", routes: {}, service: "error", error: result });
}
out.parse_detail = [];
for (const value of [null, 5, "x", {}, rawPr(), failedPr(), humanPr(), queuedPr(), { decision: { mergeable: "true", blockers: [1, "a"] }, ci: [{ status: "passed" }, { status: "failed", name: "x", output: { text: 5 } }] }]) {
  let result;
  try { result = { detail: plain(parseLocalPrDetail(value)) }; } catch (e) { result = { error: errorOf(e) }; }
  out.parse_detail.push({ input: plain(value), ...result });
}

// ---- 候補と本文 ----
const openList = async (rows) => client({ [OPEN]: { pullRequests: rows }, "/v1/repositories": repositoriesBody }).listOpenLocalPrs();
const renderRows = [rawPr(), failedPr(), humanPr(), queuedPr(), rawPr({ id: "local-pr-46", number: 46, checkStatus: "running", decision: { ...rawPr().decision, mergeable: false } }),
  humanPr({ id: "local-pr-47", number: 47, decision: { state: "failed", label: "審査失敗", mergeable: false, blockers: [] }, error: "boom", ci: [{ name: "x", status: "failed", exitCode: 2, output: { text: "y".repeat(800), truncated: false } }] }),
  rawPr({ id: "local-pr-48", number: 48, title: "😀".repeat(60), checkStatus: "draft", body: null, autoMerge: { merged: true, reason: "自動" } }),
  failedPr({ id: "local-pr-49", number: 49, decision: { state: "failed", mergeable: false, blockers: Array.from({ length: 12 }, (_, i) => `理由 ${i} ${"🎉".repeat(150)}`) },
    ci: Array.from({ length: 5 }, (_, i) => ({ name: `t${i}`, status: "failed", exitCode: i, reason: "r".repeat(200), output: { text: "o".repeat(700), truncated: i % 2 === 0 } })) }),
];
const candidates = buildTestForumCandidates(await openList(renderRows));
// C++ のテストで同じ候補を組み直すための元 (一覧の応答 2 つ)
out.candidate_source = { pullRequests: plain(renderRows), repositories: plain(repositoriesBody) };
out.candidates = plain(candidates);
// スレッドの名前は TS 版で export されていないので、作成の記録から読む
const nameGuild = fakeGuild({ forum: { id: "forum-1", availableTags: [] } });
const nameAdapter = createTestForumDiscordAdapter(nameGuild.guild, "forum-1");
out.render = [];
for (const candidate of [...candidates, { ...candidates[0], detail: null, checkStatus: "test_ok" }, { ...candidates[1], detail: null }, { ...candidates[2], detail: null },
  { ...candidates[0], url: "https://example.com/pr/42" }, { ...candidates[0], repoOrigin: "plain", title: "a\n\nb\r\nc" }]) {
  nameGuild.log.length = 0;
  await nameAdapter.create(candidate);
  out.render.push({
    candidate: plain(candidate), starter: starterContent(candidate), status: statusChangeMessage(candidate), threadName: nameGuild.log[0][1].name,
    merged: mergedMessage({ repoOrigin: candidate.repoOrigin, prNumber: candidate.prNumber, status: "merged", mergeCommitSha: null }),
  });
}

// ---- 偽の guild (Discord の面の記録) ----
function fakeGuild({ forum = null, threads = {} } = {}) {
  const log = [];
  let nextMessage = 900;
  let nextThread = 700;
  const made = {};
  const threadOf = (spec) => {
    if (made[spec.id]) return made[spec.id];
    const thread = {
      id: spec.id, type: spec.type ?? ChannelType.PublicThread, name: spec.name ?? "old", archived: spec.archived ?? false, appliedTags: spec.appliedTags ?? [],
      async setArchived(value) { log.push(["setArchived", spec.id, value]); if (spec.failArchive) throw new Error("archive failed"); thread.archived = value; },
      async setName(name) { log.push(["setName", spec.id, name]); thread.name = name; },
      async setAppliedTags(tags) { log.push(["setAppliedTags", spec.id, [...tags]]); thread.appliedTags = [...tags]; },
      async fetchStarterMessage() {
        if (spec.noStarter) throw new Error("Unknown Message");
        return { edit: async (payload) => { log.push(["starter.edit", spec.id, plain({ content: payload.content, allowedMentions: payload.allowedMentions })]); } };
      },
      async send(payload) {
        log.push(["send", spec.id, plain({ content: payload.content, allowedMentions: payload.allowedMentions, components: payload.components?.length ?? null })]);
        if (spec.failSend) throw new Error("send failed");
        return { id: `m${nextMessage++}` };
      },
      messages: {
        async fetch(id) {
          log.push(["messages.fetch", spec.id, id]);
          if (spec.noMessage) throw new Error("Unknown Message");
          return { edit: async (payload) => { log.push(["message.edit", spec.id, id, plain({ content: payload.content, components: payload.components })]); } };
        },
      },
      async delete() { log.push(["delete", spec.id]); if (spec.failDelete) throw new Error("Missing Permissions"); },
    };
    made[spec.id] = thread;
    return thread;
  };
  const guild = {
    channels: {
      cache: { get: (id) => (forum && id === forum.id ? { id: forum.id, type: forum.type ?? ChannelType.GuildForum, availableTags: forum.availableTags ?? [], threads: forumThreads } : undefined) },
      async fetch(id) {
        log.push(["fetch", id]);
        const spec = threads[id];
        if (!spec) throw new DiscordAPIError(10003, "Unknown Channel");
        if (spec.fetchError) throw new Error(spec.fetchError);
        return threadOf(spec);
      },
    },
  };
  const forumThreads = {
    async create(options) {
      log.push(["create", plain({ name: options.name, message: options.message, appliedTags: options.appliedTags ?? null })]);
      if (forum?.failCreate) throw new Error("create failed");
      const id = `t${nextThread++}`;
      threads[id] = { id };
      return threadOf({ id });
    },
  };
  return { guild, log };
}

// ---- Discord の面 ----
const surfaceRow = (over = {}) => ({
  id: 7, scope: "", repo_origin: "LUDIARS/Concordia", pr_number: 42, head_sha: SHA("a"), repo_root_path: "E:/Document/Ars/Concordia",
  head_branch: "feat/test-forum", worktree_path: null, thread_id: "th-1", status: "open", created_at: 1, closed_at: null, close_reason: null,
  content_hash: null, qa_run_id: null, run_state: "candidate", provider: "codex", model: "sol", effort: "xhigh", session_id: null, local_pr_id: null,
  controls_message_id: null, check_status: null, ...over,
});
const [cOk, cFailed, cHuman, cQueued, cRunning] = candidates;
out.discord = [];
const discordCases = [
  ["create-all-tags", { forum: { id: "forum-1", availableTags: allTags } }, async (a) => a.create(cOk)],
  ["create-failed-tags", { forum: { id: "forum-1", availableTags: allTags } }, async (a) => a.create(cFailed)],
  ["create-no-tags", { forum: { id: "forum-1", availableTags: [] } }, async (a) => a.create(cHuman)],
  ["create-missing-tag", { forum: { id: "forum-1", availableTags: allTags.filter((t) => t.name !== "審査失敗") } }, async (a) => a.create(cFailed)],
  ["create-no-forum", {}, async (a) => a.create(cOk)],
  ["create-not-forum", { forum: { id: "forum-1", type: ChannelType.GuildText } }, async (a) => a.create(cOk)],
  ["create-fails", { forum: { id: "forum-1", availableTags: allTags, failCreate: true } }, async (a) => a.create(cOk)],
  ["update-archived-changed", { forum: { id: "forum-1", availableTags: allTags }, threads: { "th-1": { id: "th-1", archived: true, name: "old", appliedTags: ["t9", "t1"] } } },
    async (a) => a.update(surfaceRow(), cOk)],
  ["update-open-same", { forum: { id: "forum-1", availableTags: allTags }, threads: { "th-1": { id: "th-1", name: "[Concordia #42] Test Forum", appliedTags: ["t4", "t5"] } } },
    async (a) => a.update(surfaceRow(), cOk)],
  ["update-same-tags-reordered", { forum: { id: "forum-1", availableTags: allTags }, threads: { "th-1": { id: "th-1", name: "x", appliedTags: ["t5", "t4", "t9"] } } },
    async (a) => a.update(surfaceRow(), cOk)],
  ["update-no-starter", { forum: { id: "forum-1", availableTags: [] }, threads: { "th-1": { id: "th-1", noStarter: true, name: "[Revisor #45] 待ち の PR " } } },
    async (a) => a.update(surfaceRow(), cQueued)],
  ["update-forum-gone", { threads: { "th-1": { id: "th-1", name: "y" } } }, async (a) => a.update(surfaceRow(), cRunning)],
  ["update-missing-tag", { forum: { id: "forum-1", availableTags: allTags.filter((t) => t.name !== "人間判断") }, threads: { "th-1": { id: "th-1", archived: true } } },
    async (a) => a.update(surfaceRow(), cHuman)],
  ["update-unknown", { forum: { id: "forum-1" } }, async (a) => a.update(surfaceRow(), cOk)],
  ["update-not-thread", { threads: { "th-1": { id: "th-1", type: ChannelType.GuildText } } }, async (a) => a.update(surfaceRow(), cOk)],
  ["update-fetch-error", { threads: { "th-1": { id: "th-1", fetchError: "rate limited" } } }, async (a) => a.update(surfaceRow(), cOk)],
  ["status-archived", { threads: { "th-1": { id: "th-1", archived: true } } }, async (a) => a.postStatusChange(surfaceRow(), cFailed)],
  ["status-open-test-ok", { threads: { "th-1": { id: "th-1" } } }, async (a) => a.postStatusChange(surfaceRow(), cOk)],
  ["status-private-thread", { threads: { "th-1": { id: "th-1", type: ChannelType.PrivateThread } } }, async (a) => a.postStatusChange(surfaceRow(), cQueued)],
  ["status-unknown", {}, async (a) => a.postStatusChange(surfaceRow(), cOk)],
  ["status-send-fails-archived", { threads: { "th-1": { id: "th-1", archived: true, failSend: true } } }, async (a) => a.postStatusChange(surfaceRow(), cHuman)],
  ["merged-archived", { threads: { "th-1": { id: "th-1", archived: true } } },
    async (a) => a.postMerged(surfaceRow(), { repoOrigin: "LUDIARS/Concordia", prNumber: 42, status: "merged", mergeCommitSha: SHA("f") })],
  ["merged-open", { threads: { "th-1": { id: "th-1" } } }, async (a) => a.postMerged(surfaceRow(), { repoOrigin: "x", prNumber: 7, status: "merged", mergeCommitSha: null })],
  ["merged-unknown", {}, async (a) => a.postMerged(surfaceRow(), { repoOrigin: "x", prNumber: 7, status: "merged", mergeCommitSha: null })],
  ["close-open", { threads: { "th-1": { id: "th-1" } } }, async (a) => a.close(surfaceRow(), "merged")],
  ["close-archived", { threads: { "th-1": { id: "th-1", archived: true } } }, async (a) => a.close(surfaceRow(), "candidate-unavailable")],
  ["close-unknown", {}, async (a) => a.close(surfaceRow(), "spawn-target-updated")],
  ["close-fails", { threads: { "th-1": { id: "th-1", failArchive: true } } }, async (a) => a.close(surfaceRow(), "merged")],
  ["clear-none", { threads: { "th-1": { id: "th-1" } } }, async (a) => a.clearControls(surfaceRow())],
  ["clear-archived", { threads: { "th-1": { id: "th-1", archived: true } } }, async (a) => a.clearControls(surfaceRow({ controls_message_id: "c-1" }))],
  ["clear-unknown", {}, async (a) => a.clearControls(surfaceRow({ controls_message_id: "c-1" }))],
  ["clear-no-message", { threads: { "th-1": { id: "th-1" } } }, async (a) => a.clearControls(surfaceRow({ controls_message_id: "c-1" }))],
];
for (const [name, setup, run] of discordCases) {
  const { guild, log } = fakeGuild(structuredClone(setup));
  const adapter = createTestForumDiscordAdapter(guild, setup.forum?.id ?? "forum-1");
  let result;
  try { result = { result: plain(await run(adapter)) }; } catch (e) { result = { error: errorOf(e) }; }
  out.discord.push({ name, setup: plain(setup), forumId: setup.forum?.id ?? "forum-1", ...result, log: plain(log) });
}
{
  const { guild, log } = fakeGuild({ forum: null });
  const adapter = createTestForumDiscordAdapter(guild, "");
  let error = null;
  try { await adapter.create(cOk); } catch (e) { error = errorOf(e); }
  out.discord.push({ name: "create-empty-forum-id", setup: {}, forumId: "", error, log: plain(log) });
}

// ---- 突き合わせ (台本) ----
// 面は記録するだけ。fail に "<method>:<prNumber>" を入れるとその回は投げる。
function recordingAdapter(log, fail) {
  let next = 1;
  const failing = (method, prNumber) => {
    const key = `${method}:${prNumber}`;
    if (fail[key] > 0) { fail[key] -= 1; throw new Error(`${method} failed for #${prNumber}`); }
  };
  const brief = (c) => ({ repoOrigin: c.repoOrigin, prNumber: c.prNumber, checkStatus: c.checkStatus, headSha: c.headSha, headBranch: c.headBranch, repoRootPath: c.repoRootPath, contentHash: c.contentHash, mergeable: c.detail?.mergeable ?? null });
  return {
    async create(c) { log.push({ method: "create", candidate: brief(c) }); failing("create", c.prNumber); return { threadId: `thread-${next++}` }; },
    async update(s, c) { log.push({ method: "update", surface: s.id, thread: s.thread_id, candidate: brief(c) }); failing("update", c.prNumber); },
    async clearControls(s) { log.push({ method: "clearControls", surface: s.id, controls: s.controls_message_id }); failing("clearControls", s.pr_number); },
    async postStatusChange(s, c) { log.push({ method: "postStatusChange", surface: s.id, runState: s.run_state, candidate: brief(c) }); failing("postStatusChange", c.prNumber); },
    async postMerged(s, t) { log.push({ method: "postMerged", surface: s.id, terminal: plain(t) }); failing("postMerged", s.pr_number); },
    async close(s, reason) { log.push({ method: "close", surface: s.id, thread: s.thread_id, reason }); failing("close", s.pr_number); },
  };
}
const ROW_COLUMNS = "id, scope, repo_origin, pr_number, head_sha, repo_root_path, head_branch, worktree_path, thread_id, status, created_at, closed_at, close_reason, content_hash, run_state, controls_message_id, check_status";
const scenarios = [
  {
    name: "new-prs-of-every-state",
    steps: [{ open: [rawPr(), failedPr(), humanPr(), queuedPr(), rawPr({ id: "local-pr-46", number: 46, checkStatus: "running" }), rawPr({ id: "local-pr-48", number: 48, checkStatus: "draft" })], terminal: [] }, { same: true }],
  },
  {
    name: "status-transitions-edit-in-place",
    steps: [
      { open: [queuedPr()], terminal: [] },
      { open: [queuedPr({ checkStatus: "running" })], terminal: [] },
      { open: [queuedPr({ checkStatus: "running", title: "改名した" })], terminal: [] },
      { open: [queuedPr({ checkStatus: "test_ok", headSha: SHA("9"), decision: { mergeable: true, state: "auto_ok", blockers: [] } })], terminal: [] },
      { open: [queuedPr({ checkStatus: "action_required" })], terminal: [] },
      { open: [queuedPr({ checkStatus: "action_required" })], terminal: [] },
    ],
  },
  {
    name: "controls-cleared-when-not-mergeable",
    seed: [{ pr: rawPr(), controls: "ctl-1" }, { pr: failedPr(), controls: "ctl-2", sameHash: true }],
    steps: [{ open: [rawPr({ decision: { ...rawPr().decision, mergeable: false } }), failedPr()], terminal: [] }, { same: true }],
  },
  {
    name: "merged-and-closed-terminals",
    seed: [{ pr: rawPr(), sameHash: true }, { pr: failedPr(), sameHash: true }, { pr: humanPr(), sameHash: true }, { pr: queuedPr(), sameHash: true }],
    steps: [
      { open: [queuedPr()], terminal: [
        { id: "local-pr-42", repository: "ludiars/concordia", number: 42, status: "merged", mergeCommitSha: SHA("e") },
        { repository: "LUDIARS/Concordia", number: 43, status: "closed" },
      ] },
      { open: [queuedPr()], terminal: [{ repository: "LUDIARS/Concordia", number: 44, status: "merged" }] },
    ],
  },
  {
    name: "terminal-list-unavailable-keeps-open",
    seed: [{ pr: rawPr(), sameHash: true }],
    steps: [{ open: [], terminalError: true }, { open: [], terminal: [] }, { open: [], terminal: [{ repository: "LUDIARS/Concordia", number: 42, status: "closed" }] }],
  },
  {
    name: "without-terminal-detail-closes",
    noTerminalDetail: true,
    seed: [{ pr: rawPr(), sameHash: true }, { pr: failedPr(), sameHash: true }],
    steps: [{ open: [], terminal: [{ repository: "LUDIARS/Concordia", number: 43, status: "merged" }] }],
  },
  {
    name: "spawn-target-changed-recreates",
    seed: [{ pr: rawPr(), sameHash: true }, { pr: failedPr(), sameHash: true, legacy: true }, { pr: humanPr(), sameHash: true, rootPath: "E:\\Document\\Ars\\Concordia\\" }],
    steps: [{ open: [rawPr({ headRef: "feat/renamed" }), failedPr(), humanPr()], terminal: [] }, { same: true }],
  },
  {
    name: "quick-terminal-backfill",
    seed: [{ pr: humanPr(), sameHash: true, closed: "merged" }],
    steps: [
      { open: [], terminal: [
        { id: "local-pr-60", repository: "LUDIARS/Concordia", number: 60, status: "merged", reviewReportVersion: 1 },
        { id: "local-pr-60", repository: "LUDIARS/Concordia", number: 60, status: "merged", reviewReportVersion: 1 },
        { id: "local-pr-61", repository: "LUDIARS/Concordia", number: 61, status: "closed", reviewReportVersion: 1 },
        { id: "local-pr-62", repository: "LUDIARS/Concordia", number: 62, status: "merged", reviewReportVersion: 1 },
        { id: "local-pr-44", repository: "LUDIARS/Concordia", number: 44, status: "merged", reviewReportVersion: 1 },
        { id: "local-pr-63", repository: "LUDIARS/Concordia", number: 63, status: "merged" },
        { id: "local-pr-64", repository: "LUDIARS/Concordia", number: 64, status: "merged", reviewReportVersion: 1 },
      ], details: {
        "local-pr-60": rawPr({ id: "local-pr-60", number: 60, status: "merged", title: null, headRef: null, headSha: null }),
        "local-pr-61": failedPr({ id: "local-pr-61", number: 61, status: "closed", reviewReport: reviewReport(SHA("b")) }),
        "local-pr-62": rawPr({ id: "local-pr-62", number: 62, reviewReport: null }),
      } },
      { open: [], terminal: [
        { id: "local-pr-60", repository: "LUDIARS/Concordia", number: 60, status: "merged", reviewReportVersion: 1 },
        { id: "local-pr-61", repository: "LUDIARS/Concordia", number: 61, status: "closed", reviewReportVersion: 1 },
      ], details: {} },
    ],
  },
  {
    name: "discord-failures-isolated-and-retried",
    steps: [
      { open: [rawPr(), failedPr(), humanPr()], terminal: [], fail: { "create:42": 1, "postStatusChange:43": 1 } },
      { open: [rawPr(), failedPr({ checkStatus: "action_required" }), humanPr({ title: "変わった" })], terminal: [], fail: { "update:44": 1 } },
      { open: [rawPr(), failedPr({ checkStatus: "action_required" }), humanPr({ title: "変わった" })], terminal: [] },
      { open: [rawPr()], terminal: [{ repository: "LUDIARS/Concordia", number: 43, status: "merged" }, { repository: "LUDIARS/Concordia", number: 44, status: "closed" }], fail: { "postMerged:43": 1, "close:44": 1 } },
      { open: [rawPr()], terminal: [{ repository: "LUDIARS/Concordia", number: 43, status: "merged" }, { repository: "LUDIARS/Concordia", number: 44, status: "closed" }] },
    ],
  },
  {
    name: "out-of-scope-closes",
    inScope: ["LUDIARS/Revisor"],
    seed: [{ pr: rawPr(), sameHash: true }, { pr: queuedPr(), sameHash: true }],
    steps: [{ open: [queuedPr()], terminal: [] }],
  },
];
out.reconcile = [];
for (const scenario of scenarios) {
  const raw = freshDb();
  const repo = makeDiscordTestSurfacesRepo(dbPort(raw), "");
  const seeded = [];
  for (const seed of scenario.seed ?? []) {
    const [pr] = await openList([seed.pr]);
    const [candidate] = buildTestForumCandidates([pr]);
    let row;
    if (seed.legacy) {
      raw.prepare(`INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at) VALUES ('', ?, ?, ?, ?, 'open', ?)`)
        .run(candidate.repoOrigin, candidate.prNumber, candidate.headSha, `seed-${candidate.prNumber}`, 5);
      row = raw.prepare("SELECT * FROM discord_test_surfaces ORDER BY id DESC LIMIT 1").get();
    } else {
      row = await repo.create({ repoOrigin: candidate.repoOrigin, prNumber: candidate.prNumber, headSha: candidate.headSha, repoRootPath: seed.rootPath ?? candidate.repoRootPath,
        headBranch: candidate.headBranch, worktreePath: null, threadId: `seed-${candidate.prNumber}`, contentHash: null, checkStatus: null });
    }
    if (seed.sameHash) await repo.updateContent(row.id, { headSha: candidate.headSha, contentHash: candidate.contentHash, checkStatus: candidate.checkStatus });
    if (seed.controls) await repo.setControlsMessageId(row.id, seed.controls);
    if (seed.closed) await repo.close(row.id, seed.closed);
    seeded.push(plain(seed));
  }
  const steps = [];
  let previous = null;
  for (const rawStep of scenario.steps) {
    const step = rawStep.same ? previous : rawStep;
    previous = step;
    const routes = { [OPEN]: { pullRequests: step.open }, "/v1/repositories": repositoriesBody };
    for (const [id, row] of Object.entries(step.details ?? {})) routes[`/v1/local-prs/${encodeURIComponent(id)}`] = { pullRequest: row };
    routes[TERMINAL] = step.terminalError ? { status: 502, body: { error: "upstream" } } : { pullRequests: step.terminal };
    const source = client(routes);
    const open = await source.listOpenLocalPrs();
    let terminals;
    try { terminals = await source.listTerminalLocalPrs(); } catch { terminals = []; }
    const log = [];
    const warns = [];
    const fail = { ...(step.fail ?? {}) };
    const result = await reconcileTestForum({
      candidates: buildTestForumCandidates(open),
      terminalPullRequests: terminals.map((t) => ({ pullRequestId: t.pullRequestId, reviewReportVersion: t.reviewReportVersion, repoOrigin: t.repository, prNumber: t.number, status: t.status, mergeCommitSha: t.mergeCommitSha })),
      ...(scenario.noTerminalDetail ? {} : { getTerminalDetail: (id) => source.getProductDetail(id) }),
      ...(scenario.inScope ? { isInScope: (origin) => scenario.inScope.includes(origin) } : {}),
      surfaces: repo,
      adapter: recordingAdapter(log, fail),
      log: { warn: (m) => warns.push(m) },
    });
    steps.push({ input: plain({ open: step.open, terminal: step.terminal ?? null, terminalError: step.terminalError ?? false, details: step.details ?? {}, fail: step.fail ?? {} }),
      result, log: plain(log), warns, rows: raw.prepare(`SELECT ${ROW_COLUMNS} FROM discord_test_surfaces ORDER BY id`).all().map((r) => ({ ...r })) });
  }
  out.reconcile.push({ name: scenario.name, noTerminalDetail: !!scenario.noTerminalDetail, inScope: scenario.inScope ?? null, seed: seeded, steps });
}

// ---- 閉じたスレッドの一括削除 ----
{
  const raw = freshDb();
  const repo = makeDiscordTestSurfacesRepo(dbPort(raw), "");
  const make = async (pr, thread, closeIt) => {
    const row = await repo.create({ repoOrigin: "LUDIARS/Concordia", prNumber: pr, headSha: SHA("a"), repoRootPath: "/r", headBranch: "b", worktreePath: null, threadId: thread, contentHash: null, checkStatus: null });
    if (closeIt) await repo.close(row.id, "merged");
  };
  await make(1, "p-1", true);
  await make(2, "p-2", true);
  await make(3, "p-3", false);
  await make(4, "p-4", true);
  await make(5, "p-5", true);
  raw.prepare("INSERT INTO discord_test_surfaces (scope, repo_origin, pr_number, head_sha, thread_id, status, created_at) VALUES ('glab', 'x', 9, 'h', 'p-9', 'closed', 1)").run();
  const { guild, log } = fakeGuild({ threads: { "p-1": { id: "p-1" }, "p-3": { id: "p-3" }, "p-4": { id: "p-4", fetchError: "rate limited" }, "p-5": { id: "p-5", failDelete: true } } });
  const lines = [];
  const result = await purgeClosedTestThreads({ guild, surfaces: repo, log: { info: (m) => lines.push(["info", m]), warn: (m) => lines.push(["warn", m]) } });
  out.purge = { result, log: plain(log), lines };
}

// ---- 削除の受付の口 ----
{
  const emitted = [];
  const app = testForumAdminRouter({ emit: (e) => emitted.push(e), now: () => NOW_MS });
  const route = app.routes.find((r) => r.method === "POST" && r.path === "/purge-closed");
  out.route = [];
  for (const body of [
    '{"subsidiary_id":null}', '{"subsidiary_id":"glab"}', "{}", '{"subsidiary_id":""}', `{"subsidiary_id":"${"a".repeat(100)}"}`, `{"subsidiary_id":"${"a".repeat(101)}"}`,
    `{"subsidiary_id":"${"😀".repeat(50)}"}`, `{"subsidiary_id":"${"😀".repeat(51)}"}`,
    '{"subsidiary_id":null,"extra":1}', "not json", "[]", '{"subsidiary_id":5}', "null", "",
  ]) {
    let response;
    const c = {
      req: { json: async () => JSON.parse(body) },
      json: (payload, status = 200) => { response = { status, body: plain(payload) }; return response; },
    };
    const before = emitted.length;
    await route.handler(c);
    out.route.push({ input: body, ...response, emitted: emitted.slice(before).map((e) => ({ type: e.type, subsidiary_id: e.subsidiary_id, ts: e.ts })) });
  }
}

process.stdout.write(`${JSON.stringify(out, null, 2)}\n`);
