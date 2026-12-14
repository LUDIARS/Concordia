// P7e の突き合わせの期待値を TS 版で書き出す (計画の §3、決定 41)。
//   node --experimental-transform-types --no-warnings native/parity/tools/revisor_write.mjs > native/parity/fixtures/revisor_write.json
// パッケージは入れない。hono は ts-loader.mjs の代わりで通し、zod は zod-lite.mjs (動く代わり) を使う。DB は node:sqlite に
// TS 版の移行を全部当てる。動かすのは TS 版そのもの: マージの失敗の分け方・プロジェクトの範囲・マージと取り下げの口 (POST)・
// 提出の判断と本文 (submitSessionLocalPr を偽の Revisor で)・結果の分からない失敗・Conflux の設定と判断・マージ後の再試遊の受付
// (MergeReturnService と createMergeObserver)・表の DDL・チェックアウトの錠 (判断と口)・サービスの版 (選び方・答えの写し・口)・
// checkout の公開の知らせ。時刻は Date.now を差し替えて決める (C++ 版のテストも同じ時刻を渡す)。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
const realNow = Date.now;
Date.now = () => NOW_MS;

const schema = await load("db/schema.ts");
const { classifyMergeFailure, RevisorMergeError } = await load("pr/revisor-merge-outcome.ts");
const { decideProjectMergeAuthorization } = await load("pr/project-merge-authorization.ts");
const { prsRouter } = await load("api/prs.ts");
const { planLocalPrSubmission, submitSessionLocalPr } = await load("pr/local-pr-submission.ts");
const { isInconclusiveSubmissionError } = await load("pr/submission-reconcile.ts");
const { RevisorRequestError } = await load("pr/revisor-http.ts");
const { readConfluxConfig } = await load("conflux/config.ts");
const { decideMergeReturn, mergeReturnKey, isMergeCommit, mergeObservationKey } = await load("conflux/merge-return-policy.ts");
const { integrationEvent } = await load("conflux/policy.ts");
const { MergeReturnService } = await load("conflux/merge-return-service.ts");
const { MergeReturnRepository } = await load("conflux/merge-return-repository.ts");
const { ConfluxRequests } = await load("conflux/requests.ts");
const { ConfluxRepository } = await load("conflux/repository.ts");
const { createMergeObserver } = await load("conflux/merge-observer.ts");
const { checkRepoOrigin, repoNameOf, repoDirNameOf } = await load("checkouts/origin-identity.ts");
const { evaluateCheckoutLock } = await load("checkouts/lock-evaluator.ts");
const { checkoutsRouter } = await load("api/checkouts.ts");
const { expandSelectors, resolveCurrentProject } = await load("service-versions/service-selectors.ts");
const { RevisorServiceVersionsClient } = await load("service-versions/revisor-versions-client.ts");
const { serviceVersionsRouter } = await load("api/service-versions.ts");
const { parseCheckoutPublishedNotice } = await load("deploy/notice.ts");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));

// ---- DB の口 (node:sqlite に TS 版の移行を全部当てる。prs.mjs と同じ) ----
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

// ---- 表の DDL (移行 152・153 を当てた後) ----
{
  const raw = freshDb();
  const table = (name) => ({
    sql: raw.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?").get(name).sql,
    columns: raw.prepare(`PRAGMA table_info(${name})`).all().map((c) => ({ ...c })),
    indexes: raw.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = ? AND sql IS NOT NULL ORDER BY name").all(name).map((r) => ({ ...r })),
  });
  out.schema = {
    conflux_hook_outbox: table("conflux_hook_outbox"),
    merge_playtest_returns: table("merge_playtest_returns"),
    merge_playtest_return_projects: table("merge_playtest_return_projects"),
    breaker_columns: raw.prepare("PRAGMA table_info(autonomous_loop_breaker)").all().map((c) => c.name),
  };
}

// ---- マージの失敗の分け方 ----
const failureCases = [
  { kind: "plain" },
  { kind: "merge", status: null },
  { kind: "merge", status: null, timedOut: true },
  { kind: "merge", status: 401 },
  { kind: "merge", status: 403, revisorError: "already merged" },
  { kind: "merge", status: 409, revisorError: "PR has already been merged" },
  { kind: "merge", status: 409, revisorError: "Already Merged" },
  { kind: "merge", status: 409, revisorError: "merge conflict with main" },
  { kind: "merge", status: 409, revisorError: "please rebase" },
  { kind: "merge", status: 409, revisorError: "PR is not open" },
  { kind: "merge", status: 409, revisorError: "PR closed" },
  { kind: "merge", status: 409, revisorError: "test_ok required" },
  { kind: "merge", status: 409, revisorError: "Gate not passed" },
  { kind: "merge", status: 409, revisorError: "check status pending" },
  { kind: "merge", status: 409, revisorError: "required check missing" },
  { kind: "merge", status: 409, revisorError: "checks have not passed" },
  { kind: "merge", status: 409, revisorError: "something else" },
  { kind: "merge", status: 409, revisorError: null },
  { kind: "merge", status: 500, revisorError: "already merged" },
  { kind: "merge", status: 422, revisorError: "conflict" },
];
out.merge_failures = failureCases.map((input) => ({
  input,
  result: classifyMergeFailure(input.kind === "plain"
    ? new Error("x")
    : new RevisorMergeError("m", { status: input.status, revisorError: input.revisorError ?? null, timedOut: input.timedOut === true })),
}));

// ---- プロジェクトの範囲 ----
const registered = new Set(["LUDIARS/Concordia", "ludiars/revisor"]);
const team = new Set(["LUDIARS/Teamed"]);
const scopeRepos = [null, "", "  ", "LUDIARS/Concordia", " LUDIARS/Concordia ", "https://github.com/LUDIARS/Concordia.git",
  "git@github.com:LUDIARS/Concordia.git", "HTTPS://GITHUB.COM/LUDIARS/Concordia", "ludiars/revisor", "LUDIARS/Revisor",
  "LUDIARS/Teamed", "LUDIARS/Unknown", "../x", "./.", "x/..", "C:/repo/Concordia", "https://gitlab.com/o/r", "o/r/x",
  "https://github.com/o", "ssh://git@github.com/o/r.git", "ö/r", "a_b.c-d/e.f_g"];
out.merge_projects = [];
for (const repository of scopeRepos) {
  out.merge_projects.push({
    repository,
    result: await decideProjectMergeAuthorization({
      localPrRepository: repository,
      isRegisteredProject: (origin) => registered.has(origin),
      isTeamRepo: async (origin) => team.has(origin),
    }),
  });
}

// ---- マージと取り下げの口 (要求者は持ち主として通し、その後ろの手順を比べる) ----
async function callPost(router, path, params, body) {
  const route = router.routes.find((r) => r.method === "POST" && r.path === path);
  const c = {
    req: { param: (name) => params[name], json: async () => body, query: () => undefined },
    json: (payload, status = 200) => ({ status, body: plain(payload) }),
  };
  try {
    return await route.handler(c);
  } catch (e) {
    return { status: 500, thrown: errorOf(e) };
  }
}
const ownerSessions = {
  findSession: async (id) => ({ id, status: "active" }),
  eventsByKind: async () => [{ kind: "inject", payload: JSON.stringify({ source: "discord:owner-1" }) }],
  recentEvents: async () => [{ kind: "inject", payload: JSON.stringify({ source: "discord:owner-1" }) }],
  appendEvent: async () => undefined,
};
const mergeScenarios = [
  { name: "merged", target: { repository: "LUDIARS/Concordia", status: "open" }, merge: "ok" },
  { name: "already_merged_precheck", target: { repository: "LUDIARS/Concordia", status: "merged" }, merge: "ok" },
  { name: "scope_unknown", target: null, merge: "ok" },
  { name: "scope_lookup_throws", target: "throw", merge: "ok" },
  { name: "scope_not_registered", target: { repository: "LUDIARS/Unknown", status: "open" }, merge: "ok" },
  { name: "team_repo", target: { repository: "LUDIARS/Teamed", status: "open" }, merge: "ok" },
  { name: "conflict", target: { repository: "LUDIARS/Concordia", status: "open" }, merge: { status: 409, revisorError: "merge conflict" } },
  { name: "race_already_merged", target: { repository: "LUDIARS/Concordia", status: "open" }, merge: { status: 409, revisorError: "already merged" } },
  { name: "timeout_then_merged", target: { repository: "LUDIARS/Concordia", status: "open" }, after: "merged", merge: { timedOut: true } },
  { name: "timeout_unknown", target: { repository: "LUDIARS/Concordia", status: "open" }, merge: { timedOut: true } },
  { name: "unreachable", target: { repository: "LUDIARS/Concordia", status: "open" }, merge: { status: null } },
  { name: "unauthorized", target: { repository: "LUDIARS/Concordia", status: "open" }, merge: { status: 401 } },
  { name: "plain_error", target: { repository: "LUDIARS/Concordia", status: "open" }, merge: "plain" },
  { name: "wrong_id", target: { repository: "LUDIARS/Concordia", status: "open", id: "other" }, merge: "ok" },
];
out.merge_route = [];
for (const scenario of mergeScenarios) {
  let merged = false;
  const router = prsRouter({
    sessions: ownerSessions,
    staff: { roleOf: async () => null },
    inputAuthority: () => "owner",
    revisor: {
      listLocalPrs: async () => [],
      getLocalPr: async (id) => {
        if (scenario.target === "throw") throw new Error("lookup failed");
        if (!scenario.target) return null;
        const status = merged && scenario.after ? scenario.after : scenario.target.status;
        return { id: scenario.target.id ?? id, repository: scenario.target.repository, status };
      },
      baseUrl: async () => "http://127.0.0.1:1",
    },
    revisorMerger: {
      mergeLocalPr: async () => {
        merged = true;
        if (scenario.merge === "ok") return;
        if (scenario.merge === "plain") throw new Error("boom");
        throw new RevisorMergeError("x", { status: scenario.merge.status ?? null, revisorError: scenario.merge.revisorError ?? null, timedOut: scenario.merge.timedOut === true });
      },
    },
    managedProjects: {
      isRegisteredProject: (origin) => registered.has(origin),
      isTeamRepo: async (origin) => team.has(origin),
    },
  });
  out.merge_route.push({ ...scenario, response: await callPost(router, "/local/:id/merge", { id: "lp-1" }, { session_id: "s-1" }) });
}
out.close_route = [];
for (const scenario of [
  { name: "closed", reason: "  不要になった  ", fail: false },
  { name: "closed_no_reason", reason: "   ", fail: false },
  { name: "closed_long_reason", reason: "あ".repeat(600), fail: false },
  { name: "close_failed", reason: null, fail: true },
]) {
  let received = null;
  const router = prsRouter({
    sessions: ownerSessions,
    staff: { roleOf: async () => null },
    inputAuthority: () => "owner",
    revisorCloser: {
      closeLocalPr: async (id, reason) => {
        received = { id, reason: reason ?? null };
        if (scenario.fail) throw new Error("Revisor local PR close failed (500) at http://127.0.0.1:1");
      },
    },
  });
  const response = await callPost(router, "/local/:id/close", { id: "lp-2" }, { session_id: "s-1", ...(scenario.reason !== null ? { reason: scenario.reason } : {}) });
  out.close_route.push({ ...scenario, response, received });
}

// ---- 提出の判断 ----
const registrations = [
  { repository: "LUDIARS/Concordia", rootPath: "/w/Concordia", baseRef: "main" },
  { repository: "LUDIARS/Revisor", rootPath: "/w/Revisor", baseRef: "Develop" },
];
const openPr = (id, headRef, checkStatus, sessionId = null, repository = "LUDIARS/Concordia") =>
  ({ id, number: Number(id.replace(/\D/g, "")) || 0, repository, headRef, status: "open", checkStatus, sessionId, reviewLane: "standard" });
const planCases = [
  { repository: "LUDIARS/Concordia", branch: null },
  { repository: "LUDIARS/Concordia", branch: "  " },
  { repository: null, branch: "feat/x" },
  { repository: "LUDIARS/Unknown", branch: "feat/x" },
  { repository: "https://github.com/ludiars/concordia.git", branch: "MAIN" },
  { repository: "LUDIARS/Revisor", branch: "develop" },
  { repository: "LUDIARS/Concordia", branch: "feat/x", hasCommits: false },
  { repository: "LUDIARS/Concordia", branch: " feat/x ", hasCommits: true },
  { repository: "LUDIARS/Concordia", branch: "feat/dup", hasCommits: true, open: [openPr("lp-3", "feat/dup", "running")] },
  { repository: "LUDIARS/Concordia", branch: "feat/dup", hasCommits: true, open: [openPr("lp-3", "feat/dup", "failed")] },
  { repository: "LUDIARS/Concordia", branch: "feat/dup", hasCommits: true, open: [openPr("lp-3", "feat/dup", "action_required")] },
  { repository: "LUDIARS/Concordia", branch: "feat/dup", hasCommits: true, fastLane: true, sessionId: "s-1", open: [openPr("lp-3", "feat/dup", "queued", "s-1")] },
  { repository: "LUDIARS/Concordia", branch: "feat/dup", hasCommits: true, fastLane: true, sessionId: "s-2", open: [openPr("lp-3", "feat/dup", "queued", "s-1")] },
  { repository: "LUDIARS/Concordia", branch: "feat/dup", hasCommits: true, open: [openPr("lp-3", "feat/dup", "failed", null, "LUDIARS/Revisor")] },
  { repository: "LUDIARS/Concordia", branch: "feat/dup", hasCommits: true, open: [{ ...openPr("lp-3", "feat/dup", "failed"), status: "merged" }] },
];
out.plan = planCases.map((input) => ({
  input,
  result: planLocalPrSubmission({
    repository: input.repository, branch: input.branch, sessionId: input.sessionId ?? null, registrations,
    openPullRequests: input.open ?? [], hasCommits: input.hasCommits ?? false, fastLane: input.fastLane === true,
  }),
}));

// ---- 提出 (偽の Revisor で submitSessionLocalPr) ----
const submitScenarios = [
  { name: "submit_english", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["feat: add thing", "fix: other"] },
  { name: "submit_japanese", request: { repository: "LUDIARS/Concordia", branch: "feat/a", sessionId: "s-9" }, commits: ["  直した  ", ""] },
  { name: "submit_no_subjects", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["   "], hasCommitsOverride: true },
  { name: "submit_authored", request: { repository: "LUDIARS/Concordia", branch: "feat/a", prContent: "  ## 本文\n手で書いた  " }, commits: ["x".repeat(250)] },
  { name: "submit_long_title", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["長".repeat(260)] },
  { name: "submit_fast_lane", request: { repository: "LUDIARS/Concordia", branch: "feat/a", sessionId: "s-1", fastLane: true }, commits: ["変更"] },
  { name: "fast_lane_without_session", request: { repository: "LUDIARS/Concordia", branch: "feat/a", fastLane: true }, commits: ["変更"] },
  { name: "skip_no_commits", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: [] },
  { name: "retry", request: { repository: "LUDIARS/Concordia", branch: "feat/dup", sessionId: "s-1" }, commits: ["変更"], open: [openPr("lp-5", "feat/dup", "failed", "s-1")] },
  { name: "retry_promote", request: { repository: "LUDIARS/Concordia", branch: "feat/dup", sessionId: "s-1", fastLane: true }, commits: ["変更"], open: [openPr("lp-5", "feat/dup", "failed", "s-1")] },
  { name: "promote", request: { repository: "LUDIARS/Concordia", branch: "feat/dup", sessionId: "s-1", fastLane: true }, commits: ["変更"], open: [openPr("lp-5", "feat/dup", "queued", "s-1")] },
  { name: "list_repositories_fails", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["変更"], failRepositories: true },
  { name: "submit_timeout_reconciled", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["変更"], submitError: "Revisor /v1/local-prs timed out after 15000ms", reconcile: [openPr("lp-8", "feat/a", "queued")] },
  { name: "submit_timeout_not_found", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["変更"], submitError: "Revisor /v1/local-prs request failed: fetch failed", reconcile: [] },
  { name: "submit_http_error", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["変更"], submitError: "Revisor /v1/local-prs failed (400): title must contain Japanese", reconcile: [openPr("lp-8", "feat/a", "queued")] },
  { name: "submit_closed_status", request: { repository: "LUDIARS/Concordia", branch: "feat/a" }, commits: ["変更"], submitStatus: "closed" },
];
out.submit = [];
for (const scenario of submitScenarios) {
  const calls = [];
  const notified = [];
  let listCount = 0;
  const gateway = {
    listRepositories: async () => {
      calls.push({ op: "listRepositories" });
      if (scenario.failRepositories) throw new RevisorRequestError("Revisor /v1/repositories failed (500)", "http_error", 500);
      return registrations;
    },
    listLocalPullRequests: async (filter) => {
      calls.push({ op: "listLocalPullRequests", filter: filter ?? null });
      listCount += 1;
      return listCount === 1 ? (scenario.open ?? []) : (scenario.reconcile ?? []);
    },
    submitLocalPullRequest: async (input) => {
      calls.push({ op: "submit", input: plain(input) });
      if (scenario.submitError) throw new Error(scenario.submitError);
      return { id: "lp-new", number: 42, repository: input.repository, headRef: input.headRef, status: scenario.submitStatus ?? "open", checkStatus: "queued", sessionId: input.sessionId ?? null, reviewLane: input.fastLane ? "fast" : "standard" };
    },
    retryLocalPullRequest: async (id, sessionId) => {
      calls.push({ op: "retry", id, sessionId: sessionId ?? null });
      return { ...openPr(id, scenario.request.branch, "queued", "s-1") };
    },
    promoteLocalPullRequest: async (id, sessionId) => {
      calls.push({ op: "promote", id, sessionId });
      return { ...openPr(id, scenario.request.branch, "queued", sessionId), reviewLane: "fast" };
    },
  };
  const result = await submitSessionLocalPr({
    revisor: gateway,
    listBranchCommits: async (repoPath, baseRef, branch) => {
      calls.push({ op: "listBranchCommits", repoPath, baseRef, branch });
      return scenario.commits;
    },
    onReviewSubmitted: async (pr) => { notified.push(pr.id); },
    log: { info: () => undefined, warn: () => undefined },
  }, {
    sessionId: scenario.request.sessionId ?? null,
    repoPath: "/w/Concordia",
    repository: scenario.request.repository,
    branch: scenario.request.branch,
    prContent: scenario.request.prContent ?? null,
    fastLane: scenario.request.fastLane === true,
  });
  await new Promise((resolve) => setTimeout(resolve, 0));
  out.submit.push({ ...scenario, result: plain(result), calls, notified });
}

// ---- 結果の分からない失敗 ----
out.inconclusive = [
  { message: "Revisor /v1/local-prs timed out after 15000ms" },
  { message: "Revisor /v1/local-prs request failed: fetch failed" },
  { message: "Revisor /v1/local-prs failed (502)" },
  { message: "Revisor /v1/local-prs failed (409): timeout in gate" },
  { message: "socket hang up" },
  { message: "ECONNRESET" },
  { message: "The operation was aborted" },
  { message: "Revisor returned an invalid local PR" },
  { message: "Revisor endpoint could not be resolved (Excubitor lookup failed; 0 fallback candidate(s) did not answer as Revisor). The request was not sent to Revisor", lookup: true },
].map((item) => ({
  ...item,
  result: isInconclusiveSubmissionError(item.lookup ? new RevisorRequestError(item.message, "lookup_failed") : new Error(item.message)),
}));

// ---- Conflux の設定 ----
const configCases = [
  {},
  { CONCORDIA_CONFLUX_INTEGRATIONS: '[{"prId":"lp-1","projectCode":"Cc","repository":"LUDIARS/Concordia","decisionId":"d1","commit":"abcdef1","extra":1}]' },
  { CONCORDIA_CONFLUX_INTEGRATIONS: '[{"prId":"lp-1","projectCode":"Cc","repository":"LUDIARS/Concordia/x","decisionId":"d1","commit":"abcdef1"}]' },
  { CONCORDIA_CONFLUX_INTEGRATIONS: '[{"prId":"lp-1","projectCode":"Cc","repository":"LUDIARS/Concordia","decisionId":"d1","commit":"ABCDEF1"}]' },
  { CONCORDIA_CONFLUX_INTEGRATIONS: '[{"prId":"","projectCode":"Cc","repository":"o/r","decisionId":"d1","commit":"abcdef1"}]' },
  { CONCORDIA_CONFLUX_INTEGRATIONS: "not json" },
  { CONCORDIA_CONFLUX_INTEGRATIONS: "  " },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":["windows"],"agent":"ingenium","build":false}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":["windows","linux"],"agent":"ingenium"}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":["windows"]}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":["windows"],"agent":"dots"}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":["windows"],"agent":"robot"}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":[],"agent":"ingenium"}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":["w"],"agent":"ingenium","extra":true}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"-bad":{"platforms":["w"],"agent":"ingenium"}}' },
  { CONCORDIA_MERGE_PLAYTEST_RETURN: '{"Cc":{"platforms":["w"],"agent":"ingenium","build":"yes"}}' },
  { CONFLUX_URL: "http://127.0.0.1:12931/", CONFLUX_HOOK_TOKEN: " tok " },
  { CONFLUX_URL: "https://conflux.example.com/base//", CONFLUX_HOOK_TOKEN: "tok" },
  { CONFLUX_URL: "http://localhost:9000" },
  { CONFLUX_URL: "http://example.com", CONFLUX_HOOK_TOKEN: "tok" },
  { CONFLUX_URL: "https://user:pw@conflux.example.com", CONFLUX_HOOK_TOKEN: "tok" },
  { CONFLUX_URL: "https://conflux.example.com/?q=1", CONFLUX_HOOK_TOKEN: "tok" },
  { CONFLUX_URL: "ftp://conflux.example.com", CONFLUX_HOOK_TOKEN: "tok" },
  { CONFLUX_URL: "http://[::1]:7000/x", CONFLUX_HOOK_TOKEN: "tok" },
];
out.conflux_config = configCases.map((env) => {
  try {
    const config = readConfluxConfig(env);
    return { env, result: { integrations: config.integrations, mergeReturns: config.mergeReturns, hook: config.hook } };
  } catch (e) {
    return { env, error: errorOf(e) };
  }
});

// ---- 判断 ----
out.merge_return_policy = {
  decide: [[true, true, "CLOSED"], [false, false, "OPEN"], [false, true, "OPEN"], [false, true, "CLOSED"], [true, false, "OPEN"]]
    .map(([duplicate, enabled, status]) => ({ duplicate, enabled, breaker_open: status === "OPEN", result: decideMergeReturn(duplicate, enabled, { status }) })),
  keys: [{ project_code: "Cc", merge_commit_sha: "a".repeat(40), branch: "main" }].map((t) => ({ target: t, key: mergeReturnKey(t) })),
  is_merge_commit: [null, "", "a".repeat(40), "A".repeat(40), "a".repeat(39), "g".repeat(40), "0123456789abcdef0123456789abcdef01234567"]
    .map((sha) => ({ sha, result: isMergeCommit(sha) })),
  observation_keys: [["Cc", "lp-1", "a".repeat(40)], ["プ", "lp\"2", "b".repeat(40)], ["a/b", "x\\y", "c"]]
    .map(([code, id, sha]) => ({ code, id, sha, result: mergeObservationKey(code, id, sha) })),
  integration: [
    { pr: { id: "lp-1", status: "merged", repository: "ludiars/concordia", headSha: "abcdef1234" } },
    { pr: { id: "lp-1", status: "open", repository: "LUDIARS/Concordia", headSha: "abcdef1234" } },
    { pr: { id: "lp-1", status: "merged", repository: "LUDIARS/Other", headSha: "abcdef1234" } },
    { pr: { id: "lp-1", status: "merged", repository: "LUDIARS/Concordia", headSha: "0bcdef1234" } },
  ].map(({ pr }) => ({ pr, result: integrationEvent({ decisionId: "d1", projectCode: "Cc", repository: "LUDIARS/Concordia", commit: "abcdef1" }, pr) })),
  retry: [0, 1, 2, 5, 6, 7, 20].map((attempts) => ({ attempts, result: Math.min(60_000 * 2 ** Math.min(attempts, 6), 3_600_000) })),
};

// ---- マージ後の再試遊の受付 (MergeReturnService と createMergeObserver) ----
{
  const raw = freshDb();
  const db = dbPort(raw);
  const repo = new ConfluxRepository(db);
  const settings = {
    Cc: { platforms: ["windows"], agent: "ingenium", build: false },
    Bd: { platforms: ["windows"], agent: "ingenium", build: true },
  };
  let breaker = { status: "CLOSED", reason: null };
  const recorded = [];
  const service = new MergeReturnService({
    settings: (code) => settings[code],
    breaker: async () => breaker,
    requests: new ConfluxRequests(repo, { canSpawn: async () => null, launch: async () => false, canBuild: () => false }),
    instructions: { registerInTransaction: (work) => db.transaction((tx) => work(tx, async () => { throw new Error("no instructions"); }), { mode: "write" }) },
    now: () => NOW_MS,
    onRecorded: (record) => recorded.push(plain(record)),
  });
  const mergeRepo = new MergeReturnRepository(db);
  const enabledAt = await mergeRepo.syncEnabledProjects(["Cc", "Bd"], NOW_MS - 3_600_000);
  const projects = [
    { code: "Cc", repo_origin: "LUDIARS/Concordia" },
    { code: "Bd", repo_origin: "https://github.com/LUDIARS/Board.git" },
    { code: "Off", repo_origin: "LUDIARS/Off" },
  ];
  const sha = (c) => c.repeat(40);
  const details = new Map();
  const reports = [];
  const observer = createMergeObserver({
    enabledAt,
    repository: mergeRepo,
    service,
    projects: {
      list: () => projects,
      findByRepoOrigin: (origin) => projects.find((p) => p.repo_origin.toLowerCase().replace(/^https:\/\/github\.com\//, "").replace(/\.git$/, "") === origin.toLowerCase()) ?? null,
    },
    pullRequest: async (id) => {
      const d = details.get(id);
      if (d === "throw") throw new Error("detail failed");
      return d ?? null;
    },
    listMerges: async (since) => {
      reports.push(`listMerges since ${since}`);
      return summaries;
    },
    report: (m) => reports.push(m),
  });
  const at = (ms) => new Date(ms).toISOString();
  const lpr = (id, repository, mergeCommitSha, updatedAt, extra = {}) => ({ id, number: 1, repository, title: "", author: "", status: "merged", checkStatus: "passed",
    headRef: "", baseRef: "main", headSha: "", mergeCommitSha, createdAt: "", updatedAt, ...extra });
  const steps = [];
  const observe = async (label, pr) => steps.push({ label, pr, result: await observer.observe(pr) });
  await observe("queued", lpr("lp-1", "LUDIARS/Concordia", sha("1"), at(NOW_MS - 1000)));
  await observe("same_again", lpr("lp-1", "LUDIARS/Concordia", sha("1"), at(NOW_MS - 1000)));
  await observe("duplicate_other_pr", lpr("lp-2", "LUDIARS/Concordia", sha("1"), at(NOW_MS - 900)));
  await observe("old", lpr("lp-3", "LUDIARS/Concordia", sha("3"), at(NOW_MS - 7_200_000)));
  await observe("no_base", lpr("lp-4", "LUDIARS/Concordia", sha("4"), at(NOW_MS - 800), { baseRef: "" }));
  await observe("not_merged", lpr("lp-5", "LUDIARS/Concordia", sha("5"), at(NOW_MS - 800), { status: "open" }));
  await observe("bad_sha", lpr("lp-6", "LUDIARS/Concordia", "abc", at(NOW_MS - 800)));
  await observe("unregistered", lpr("lp-7", "LUDIARS/Nowhere", sha("7"), at(NOW_MS - 800)));
  await observe("disabled", lpr("lp-8", "LUDIARS/Off", sha("8"), at(NOW_MS - 800)));
  await observe("build_rejected", lpr("lp-9", "LUDIARS/Board", sha("9"), at(NOW_MS - 800)));
  breaker = { status: "OPEN", reason: "consecutive_failures" };
  await observe("breaker_open", lpr("lp-10", "LUDIARS/Concordia", sha("a"), at(NOW_MS - 700)));
  await observe("duplicate_while_open", lpr("lp-11", "LUDIARS/Concordia", sha("1"), at(NOW_MS - 700)));
  breaker = { status: "CLOSED", reason: null };
  var summaries = [
    lpr("lp-20", "ludiars/concordia", sha("b"), at(NOW_MS - 500)),
    lpr("lp-21", "LUDIARS/Concordia", sha("c"), at(NOW_MS - 400)),
    lpr("lp-22", "LUDIARS/Concordia", sha("d"), at(NOW_MS - 300)),
    lpr("lp-23", "LUDIARS/Concordia", sha("e"), at(NOW_MS - 200)),
    lpr("lp-1", "LUDIARS/Concordia", sha("1"), at(NOW_MS - 1000)),
    lpr("lp-24", "LUDIARS/Concordia", "short", at(NOW_MS - 100)),
    lpr("lp-25", "LUDIARS/Off", sha("f"), at(NOW_MS - 100)),
    lpr("lp-26", "LUDIARS/Concordia", sha("2"), at(NOW_MS - 7_200_000)),
  ];
  details.set("lp-20", lpr("lp-20", "LUDIARS/Concordia", sha("b"), at(NOW_MS - 500)));
  details.set("lp-21", lpr("lp-21", "LUDIARS/Concordia", sha("0"), at(NOW_MS - 400)));
  details.set("lp-22", "throw");
  await observer.discover(new AbortController().signal);
  const rows = raw.prepare("SELECT project_code, merge_commit_sha, branch, observation_key, status, reason, build_key, instruction_id, observed_at FROM merge_playtest_returns ORDER BY id").all().map((r) => ({ ...r }));
  const projectRows = raw.prepare("SELECT project_code, enabled_at FROM merge_playtest_return_projects ORDER BY project_code").all().map((r) => ({ ...r }));
  out.merge_returns = { enabled_at: Object.fromEntries(enabledAt), steps, reports, recorded, rows, projects: projectRows };
}

// ---- チェックアウトの錠 ----
out.origin_checks = [null, "", "  ", "LUDIARS/Concordia", "https://github.com/LUDIARS/Concordia.git", "https://tok@github.com/o/r.git",
  "git@github.com:o/r.git", "user:pw@github.com:o/r.git", "ssh://git@github.com/o/r.git", "o/r@x", "C:/repos/x", "o/r/x"]
  .map((input) => ({ input, result: checkRepoOrigin(input) }));
out.repo_names = ["LUDIARS/Concordia", "o/R.GIT", "x", "", "a/b/"].map((origin) => ({ origin, result: repoNameOf(origin) }));
out.repo_dir_names = ["C:\\Work\\Concordia\\", "/w/Revisor", "x", ""].map((path) => ({ path, result: repoDirNameOf(path) }));
const lockSession = (id, extra) => ({ id, status: "active", repo_path: "/w/other", repo_origin: null, target_project: null, branch: null,
  current_task: null, started_at: 100, ...extra });
const claim = (id, extra) => ({ id, service: "concordia", session_id: "c-1", branch: null, note: "テスト中", started_at: 200, released_at: null, ...extra });
const lockCases = [
  { name: "free", sessions: [], claims: [] },
  { name: "session_repo", sessions: [lockSession("a", { repo_path: "/W/Concordia/" , branch: "x", current_task: "作業" })], claims: [] },
  { name: "session_root_umbrella", sessions: [lockSession("a", { repo_path: "/w" })], claims: [], roots: ["/w/"] },
  { name: "session_declared", sessions: [lockSession("a", { repo_path: "/w", target_project: "/w/concordia" })], claims: [], roots: ["/w"] },
  { name: "inactive", sessions: [lockSession("a", { repo_path: "/w/Concordia", status: "ended" })], claims: [] },
  { name: "branch_in_use_origin", sessions: [lockSession("b", { repo_origin: "https://github.com/ludiars/concordia.git", branch: "refs/heads/feat/x" })], claims: [] },
  { name: "branch_other_repo", sessions: [lockSession("b", { repo_origin: "LUDIARS/Other", branch: "feat/x" })], claims: [] },
  { name: "claim_service", sessions: [], claims: [claim(1, { service: " Concordia " })] },
  { name: "claim_dir", sessions: [], claims: [claim(1, { service: "concordia-dir" })], path: "/w/Concordia-Dir" },
  { name: "claim_session", sessions: [lockSession("c-1", { repo_path: "/w/Concordia", status: "active", branch: "dev" })], claims: [claim(1, { service: "other" })] },
  { name: "claim_session_loose", sessions: [lockSession("c-1", { repo_origin: "LUDIARS/Concordia", branch: "dev" })], claims: [claim(1, { service: "other", branch: "feat/y" })] },
  { name: "claim_and_branch", sessions: [lockSession("b", { repo_origin: "LUDIARS/Concordia", branch: "feat/x" })], claims: [claim(1)] },
  { name: "all", sessions: [lockSession("a", { repo_path: "/w/Concordia" }), lockSession("b", { repo_origin: "LUDIARS/Concordia", branch: "feat/x" })], claims: [claim(1), claim(2, { service: "nope" })] },
  { name: "claim_empty_service", sessions: [], claims: [claim(1, { service: "  " })] },
];
out.lock = lockCases.map((item) => ({
  ...item,
  result: evaluateCheckoutLock({
    query: { repo_origin: "LUDIARS/Concordia", repo_path: item.path ?? "/w/Concordia", branch: "feat/x" },
    sessions: item.sessions, claims: item.claims, workspaceRoots: item.roots ?? [],
  }),
}));
async function callGet(router, path, query) {
  const route = router.routes.find((r) => r.method === "GET" && r.path === path);
  const u = new URLSearchParams(query);
  const c = {
    req: { query: (name) => u.get(name) ?? undefined, queries: (name) => (u.getAll(name).length ? u.getAll(name) : undefined), param: () => undefined },
    json: (payload, status = 200) => ({ status, body: plain(payload) }),
  };
  try {
    return await route.handler(c);
  } catch (e) {
    return { status: 500, thrown: errorOf(e) };
  }
}
out.lock_route = [];
for (const [name, query, claims] of [
  ["missing", "", []],
  ["missing_branch", "repo_path=/w/Concordia", []],
  ["bad_origin", "repo_path=/w/Concordia&branch=x&repo_origin=https://tok@github.com/o/r", []],
  ["no_origin", "repo_path=/w/Concordia&branch=x", []],
  ["claims_unwired", "repo_path=/w/Concordia&branch=x&repo_origin=LUDIARS/Concordia", null],
  ["claims_throw", "repo_path=/w/Concordia&branch=x&repo_origin=LUDIARS/Concordia", "throw"],
  ["allowed", "repo_path=%20/w/Concordia%20&branch=%20x%20&repo_origin=LUDIARS/Concordia", []],
  ["held", "repo_path=/w/Concordia&branch=x&repo_origin=LUDIARS/Concordia", [claim(3)]],
]) {
  const logs = [];
  const router = checkoutsRouter({
    sessions: { findAllActive: async () => [] },
    claims: claims === null ? undefined : { listActive: async (now) => { if (claims === "throw") throw new Error("db closed"); logs.push(`listActive ${now}`); return claims; } },
    resolveWorkspaceRoots: () => [],
    log: { info: (m) => logs.push(`info ${m}`), warn: (m) => logs.push(`warn ${m}`), error: (m) => logs.push(`error ${m}`) },
  });
  out.lock_route.push({ name, query, response: await callGet(router, "/lock", query), logs });
}

// ---- サービスの版 ----
const projectRows = [
  { code: "Cc", project: "Concordia", repo_path: "C:\\w\\Concordia\\", repo_origin: "LUDIARS/Concordia" },
  { code: "Rv", project: "Revisor", repo_path: "/w/Revisor", repo_origin: null },
];
const lookup = {
  list: () => projectRows,
  findByCode: (code) => projectRows.find((r) => r.code === code) ?? null,
  findByRepoOrigin: (origin) => projectRows.find((r) => r.repo_origin && r.repo_origin.toLowerCase() === origin.toLowerCase()) ?? null,
};
out.selectors = [[["Cc"]], [["Cc,Rv", " Cc "]], [["", " , "]], [["unknown", "Unknown", "unknown"]], [["Concordia", "Cc"]]]
  .map(([selectors]) => ({ selectors, result: expandSelectors(lookup, selectors) }));
out.current_project = [
  { repoPath: "/x", repoOrigin: "ludiars/concordia" },
  { repoPath: "c:/W/concordia", repoOrigin: null },
  { repoPath: "/w/Revisor/", repoOrigin: "LUDIARS/Other" },
  { repoPath: "/nowhere", repoOrigin: null },
].map((context) => {
  try { return { context, result: resolveCurrentProject(lookup, context) }; } catch (e) { return { context, error: errorOf(e) }; }
});
const versionBodies = [
  { status: 200, body: { versions: [
    { requested: "Concordia", found: true, services: [{ service: "concordia", name: "Concordia", repository: "LUDIARS/Concordia", port: 3000, version: "1.2.3",
      running: { reachable: true, version: "1.2.3", error: null }, packageVersion: "1.2.3", releaseVersion: "1.2.2", releaseStatus: "behind",
      latestReleaseTag: "v1.2.2", unreleasedCommits: 4, drift: ["release", 3, "x"] }, { name: "no code" }, "junk", { service: "bare", port: 1.5, running: "x" }] },
    { requested: "", found: true }, { found: false }, null, { requested: "Missing", found: "yes", services: "x" },
  ] } },
  { status: 200, body: { versions: "x" } },
  { status: 404, body: { error: "unknown service" } },
  { status: 500, body: "nope" },
];
out.versions_client = [];
for (const item of versionBodies) {
  const urls = [];
  const client = new RevisorServiceVersionsClient({
    revisor: { baseUrl: async () => "http://127.0.0.1:12930" },
    fetchImpl: async (url, init) => {
      urls.push({ url, headers: init.headers });
      return new Response(typeof item.body === "string" ? item.body : JSON.stringify(item.body), { status: item.status });
    },
  });
  try {
    out.versions_client.push({ ...item, result: await client.versions(["Concordia", "a b&c"]), urls });
  } catch (e) {
    out.versions_client.push({ ...item, error: errorOf(e), urls });
  }
}
out.versions_route = [];
for (const [name, query, mode] of [
  ["unconfigured", "service=Cc", "none"],
  ["explicit", "service=Cc&service=%20Rv,Cc%20&service=", "ok"],
  ["blank_service_no_cwd", "service=%20", "ok"],
  ["cwd_registered", "cwd=/x", "ok"],
  ["cwd_unknown", "cwd=/nowhere", "ok"],
  ["cwd_invalid", "cwd=relative", "ok"],
  ["lookup_failed", "service=Cc", "fail"],
]) {
  const logs = [];
  const router = serviceVersionsRouter({
    projectCodes: lookup,
    versions: mode === "none" ? undefined : { versions: async (services) => { if (mode === "fail") throw new Error("Revisor service versions failed (502)"); return services.map((s) => ({ requested: s, found: false, services: [] })); } },
    inspectRepo: async (cwd) => {
      if (cwd === "relative") throw new Error("implementation bind: repository/invalid_cwd");
      return cwd === "/x" ? { repoPath: "/x", repoOrigin: "LUDIARS/Concordia" } : { repoPath: cwd, repoOrigin: null };
    },
    log: { warn: (m) => logs.push(m) },
  });
  out.versions_route.push({ name, query, response: await callGet(router, "/", query), logs });
}

// ---- checkout の公開の知らせ ----
out.checkout_notices = [
  "", "checkout_published LUDIARS/Concordia#12 abcdef1", "Checkout Published: Concordia#7 at 0123456789abcdef0123456789abcdef01234567",
  "checkout-publish-skipped Concordia#7 abcdef1", "Revisor が checkout を main に前進させました (abc1234)", "nothing here abcdef1",
  "checkout published deadbeef before LUDIARS/Concordia#99", "checkout published without label", "checkout published #12 ab12cd3",
  "checkout published abcdefg1234567",
].map((text) => ({ text, result: parseCheckoutPublishedNotice(text) }));

Date.now = realNow;
const fixture = { note: "TS 版 (src/) で書き出した P7e の期待値。native/parity/tools/revisor_write.mjs で作り直す", ...out };
process.stdout.write(`${JSON.stringify(fixture, null, 1)}\n`);
