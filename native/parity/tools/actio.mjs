// P7b の突き合わせの期待値を TS 版で書き出す (計画の §3、決定 38)。
//   node --experimental-transform-types --no-warnings native/parity/tools/actio.mjs > native/parity/fixtures/actio.json
// パッケージは入れない。zod は zod-lite.mjs (動く代わり) を ts-loader.mjs に出させ、pino などは何でも通す代わりにする。
// 動かすのは TS 版そのもの: Actio の運び口 (ActioTransport) を台本どおりに答える偽の fetch と Excubitor で回し、
// 送った要求 (URL・method・ヘッダー・本文)・結果・失敗の文言・ログの文を書き出す。紐付けの読み取り・合わせ方、
// ページ送り、失敗の分け方、Gen5 の Actio の読み書き・採用のジョブ、Conflux の口も同じく TS 版の答えを書き出す。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const { ActioTransport } = await load("taskflow/actio-transport.ts");
const { withActingFor, actingForHeaders } = await load("taskflow/actio-acting-for.ts");
const { classifyActioRequestFailure } = await load("taskflow/actio-request-failure.ts");
const { actioReadRetryDelay } = await load("taskflow/actio-read-retry.ts");
const { describeTaskflowFailure } = await load("taskflow/failure.ts");
const { actioTaskPagePath, nextActioTaskCursor, readAllActioTasks } = await load("taskflow/actio-task-pages.ts");
const { readActioBindings, repositoryKey } = await load("taskflow/actio-binding.ts");
const { matchesActioBindingScope } = await load("taskflow/actio-binding-scope.ts");
const { mergeActioProjectBindings, createActioBindingReader } = await load("taskflow/actio-project-binding.ts");
const { listLocalActioProjects, LOCAL_ACTIO_ACCESS } = await load("taskflow/actio-projects.ts");
const { taskTeamInScope, lateBoundTeam, selectActioTeam, failureTeamCandidates } = await load("taskflow/actio-team-selection.ts");
const { ActioWorkflowClient, workflowStatus } = await load("taskflow/actio-task-client.ts");
const { ActioGen5Tasks, gen5ActioTaskQuery, selectGen5ActioBinding } = await load("gen5-flow/adapters/actio-tasks.ts");
const { ActioGen5TaskWriter } = await load("gen5-flow/adapters/actio-task-writer.ts");
const { Gen5AdoptionJob } = await load("gen5-flow/application/adoption-job.ts");
const { parseConfluxTides, proposeResult, gen5ConfluxTarget, HttpGen5Conflux } = await load("gen5-flow/adapters/conflux-client.ts");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
// JSON に載せるため undefined の鍵を落とし、値の形だけを残す
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));
const wellFormed = (v) => (typeof v === "string" ? v.toWellFormed() : Array.isArray(v) ? v.map(wellFormed)
  : v && typeof v === "object" ? Object.fromEntries(Object.entries(v).map(([k, x]) => [k, wellFormed(x)])) : v);

// ---- 純関数 ----
out.request_failure = [];
for (const method of ["GET", "POST", "PATCH"]) {
  for (const timedOut of [false, true]) {
    for (const invalidJson of [false, true]) {
      out.request_failure.push({ method, timed_out: timedOut, invalid_json: invalidJson,
        message: classifyActioRequestFailure(method, timedOut, invalidJson) });
    }
  }
}

out.read_retry = [];
for (const method of ["GET", "POST", "PATCH"]) {
  for (const reason of ["actio_unreachable", "actio_read_timeout", "actio_request_rejected", "actio_response_invalid", "actio_outcome_unknown"]) {
    for (const attempt of [1, 2]) {
      for (const remaining of [150, 151, 5000]) {
        for (const status of [null, 403, 500, 502, 503, 504]) {
          out.read_retry.push({ method, reason, attempt, remaining_ms: remaining, status,
            delay: actioReadRetryDelay(method, reason, attempt, remaining, status ?? undefined) });
        }
      }
    }
  }
}

const KNOWN_MESSAGES = [
  "CONCORDIA_ACTIO_TASK_BINDINGS is required and must be JSON", "Invalid CONCORDIA_ACTIO_TASK_BINDINGS",
  "Actio binding repoPath must be absolute", "Subsidiary Actio binding requires teamId",
  "Duplicate Actio project ownership binding", "Invalid Actio authentication binding", "Actio task credential is required",
  "Actio task project binding missing or ambiguous", "Actio project registration is ambiguous",
  "Actio project team registration is ambiguous", "Actio team is not registered for the project",
  "Invalid Actio project list response", "Task repository identity could not be resolved", "Actio task service unavailable",
  "Actio read timed out", "Actio read connection failed", "Actio service lookup failed", "Actio task identity mismatch",
  "Actio task authentication mode mismatch", "Actio task ownership mismatch", "Actio task team access mismatch",
  "Actio dependency ownership mismatch", "Invalid Actio task list response", "Invalid Actio task response",
  "Actio source identity mismatch", "Invalid Actio team list response", "Invalid Actio read response",
  "Actio task list cursor repeated", "Actio task list exceeded the page limit",
  "Actio task request identity reused with different content",
  "Actio task already associated with a delegation; inspect that run before retry",
  "Legacy task file references require explicit Actio migration", "Actio task reference required",
  "Actio task request outcome unknown; reconcile using the same task identity",
  "Task working session changed", "Invalid Actio session metadata",
  "Actio task request rejected (403)", "Actio task request rejected (422)", "Actio task request rejected (42)",
  "Actio task request rejected (5030)", "Actio task request rejected (403) ", "secret-token task body", "",
];
out.describe = KNOWN_MESSAGES.map((input) => ({ input, ...describeTaskflowFailure(new Error(input)) }));

const queries = [
  [["scope", "all"], ["pluginId", "concordia"]],
  [["scope", "owned"], ["project", "P 1&x=y"], ["pluginId", "concordia.taskflow.v3"], ["team_id", "チーム"]],
  [["scope", "all"], ["limit", "3"], ["cursor", "old"]],
  [],
];
out.page_path = [];
for (const query of queries) {
  for (const cursor of [null, "", "c-2", "a b/ü"]) {
    out.page_path.push({ query, cursor, path: actioTaskPagePath(new URLSearchParams(query), cursor) });
  }
}
out.next_cursor = [{}, { nextCursor: null }, { nextCursor: "" }, { nextCursor: "c-2" }].map((page) => ({ page, cursor: nextActioTaskCursor(page) }));

// ページ送り (任意の項目の形。id が文字列の行だけを通す)
const { z } = await import("zod");
const PageItem = z.object({ id: z.string() });
const pageScenarios = [
  { name: "old single page", pages: [{ tasks: [{ id: "a", description: "本文" }, { id: "b", description: null }] }] },
  { name: "follows cursors", pages: [{ tasks: [{ id: "a" }], nextCursor: "c-2" }, { tasks: [{ id: "b" }], nextCursor: "c-3" }, { tasks: [{ id: "c" }], nextCursor: null }] },
  { name: "repeated cursor", pages: [{ tasks: [{ id: "a" }], nextCursor: "same" }, { tasks: [{ id: "b" }], nextCursor: "same" }] },
  { name: "no task array", pages: [{ items: [] }] },
  { name: "bad item", pages: [{ tasks: [{ id: 1 }] }] },
  { name: "null cursor kind", pages: [{ tasks: [], nextCursor: 5 }] },
  { name: "not an object", pages: [[{ id: "a" }]] },
];
out.pages = [];
for (const scenario of pageScenarios) {
  const paths = [];
  let index = 0;
  let result = null;
  let error = null;
  try {
    result = await readAllActioTasks(async (path) => {
      paths.push(path);
      return scenario.pages[Math.min(index++, scenario.pages.length - 1)];
    }, new URLSearchParams({ scope: "all", pluginId: "concordia" }), PageItem);
  } catch (e) { error = errorOf(e); }
  out.pages.push({ ...scenario, paths, result: plain(result), error });
}

const PATHS = [
  "E:/Document/Ars/Concordia", "E:\\Document\\Ars\\Concordia\\", "e:/document/ars/concordia", "/srv/Concordia/",
  "/srv/concordia", "/srv/Concordia/../Ergo", "/srv//a/./b/", "/", "//", "///x", "C:\\", "C:/a/../..", "C:", "c:x",
  "\\\\server\\share\\dir\\", "//server/share/x/../y", "D:/LUDIARS/ICE", "relative/x", "./x", "../x", "",
  "C:\\a\\b\\..\\c\\.\\d", "/a/b/../../../c", "E:/Document/Ars/.wt-elegantia",
];
out.repository_key = PATHS.map((input) => ({ input, key: repositoryKey(input) }));

const HQ = { repoPath: "E:/Document/Ars/Concordia", project: "Concordia", projectId: "project-1", ownerId: "owner-1",
  tokenEnv: "CONCORDIA_ACTIO_TASK_TOKEN", subsidiaryId: null, teamId: null };
const LOCAL = { ...HQ, ownerId: "actio-local", authMode: "loopback", tokenEnv: undefined };
const bindingsEnv = (bindings) => ({ CONCORDIA_ACTIO_TASK_BINDINGS: JSON.stringify(bindings) });
const envCases = [
  {}, bindingsEnv([]), bindingsEnv([HQ]), bindingsEnv([LOCAL]), bindingsEnv([{ ...LOCAL, teamId: "team-1" }]),
  bindingsEnv([{ ...LOCAL, ownerId: "owner-1" }]), bindingsEnv([{ ...LOCAL, subsidiaryId: "sub-1" }]),
  bindingsEnv([{ ...LOCAL, tokenEnv: "TOKEN" }]), bindingsEnv([{ ...HQ, tokenEnv: undefined }]),
  { EXCUBITOR_SERVICE_CONFIG_JSON: JSON.stringify({ actioTaskBindings: [LOCAL], unrelated: true }) },
  { EXCUBITOR_SERVICE_CONFIG_JSON: JSON.stringify({ actioTaskBindings: [LOCAL] }), ...bindingsEnv([HQ]) },
  { EXCUBITOR_SERVICE_CONFIG_JSON: JSON.stringify({ actioTaskBindings: [LOCAL] }), CONCORDIA_ACTIO_TASK_BINDINGS: "" },
  { EXCUBITOR_SERVICE_CONFIG_JSON: "{" }, { EXCUBITOR_SERVICE_CONFIG_JSON: "null" }, { EXCUBITOR_SERVICE_CONFIG_JSON: "[]" },
  { EXCUBITOR_SERVICE_CONFIG_JSON: "{}" }, { EXCUBITOR_SERVICE_CONFIG_JSON: '{"actioTaskBindings":[]}' },
  { EXCUBITOR_SERVICE_CONFIG_JSON: '{"actioTaskBindings":null}' }, { EXCUBITOR_SERVICE_CONFIG_JSON: '{"actioTaskBindings":{}}' },
  { CONCORDIA_ACTIO_TASK_BINDINGS: "{" }, { CONCORDIA_ACTIO_TASK_BINDINGS: "null" }, { CONCORDIA_ACTIO_TASK_BINDINGS: "{}" },
  bindingsEnv([{ repoPath: HQ.repoPath, project: HQ.project, projectId: HQ.projectId, ownerId: HQ.ownerId, tokenEnv: HQ.tokenEnv }]),
  bindingsEnv([{ ...HQ, extra: 1 }]), bindingsEnv([{ ...HQ, ownerId: "anonymous" }]), bindingsEnv([{ ...HQ, tokenEnv: "actio-token" }]),
  bindingsEnv([{ ...HQ, tokenEnv: "A1_B" }]), bindingsEnv([{ ...HQ, tokenEnv: "1A" }]), bindingsEnv([{ ...HQ, repoPath: "Concordia" }]),
  bindingsEnv([{ ...HQ, repoPath: "\\\\srv\\share" }]), bindingsEnv([{ ...HQ, repoPath: "/srv/x" }]), bindingsEnv([{ ...HQ, repoPath: "C:x" }]),
  bindingsEnv([{ ...HQ, subsidiaryId: "sub-1", teamId: null }]),
  bindingsEnv([HQ, { ...HQ, repoPath: "E:/Document/Ars/Other", project: "Other" }]),
  bindingsEnv([HQ, { ...HQ, repoPath: "E:/Document/Ars/Other", project: "Other", subsidiaryId: "sub-1", teamId: "team-1" }]),
  bindingsEnv([{ ...HQ, authMode: "bearer" }]), bindingsEnv([{ ...HQ, authMode: "other" }]), bindingsEnv([{ ...HQ, authMode: null }]),
  bindingsEnv([{ ...HQ, project: "" }]), bindingsEnv([{ ...HQ, teamId: "" }]), bindingsEnv([{ ...HQ, subsidiaryId: 3 }]),
  bindingsEnv([{ ...HQ, repoPath: 5 }]), bindingsEnv([null]), bindingsEnv({}), { CONCORDIA_ACTIO_TASK_BINDINGS: "[1]" },
  bindingsEnv([{ ...LOCAL, teamId: "t", subsidiaryId: null }, { ...LOCAL, teamId: "t", repoPath: "/x" }]),
];
out.read_bindings = envCases.map((env) => {
  try { return { env, result: plain(readActioBindings(env)) }; } catch (e) { return { env, error: errorOf(e) }; }
});

const SCOPES = [undefined, { project: "concordia" }, { project: "Other" }, { repoPath: "e:\\document\\ars\\concordia\\" }, { repoPath: "/srv/x" }];
out.scope_match = [];
for (const binding of [{ project: "Concordia", repoPath: "E:/Document/Ars/Concordia" }, { project: "ÄBC", repoPath: "/srv/x/" }]) {
  for (const scope of [...SCOPES, { project: "äbc" }, { project: "ÄBC" }]) {
    out.scope_match.push({ binding, scope: scope ?? null, match: matchesActioBindingScope(binding, scope) });
  }
}

const repo = { code: "El", project: "Elegantia", repo_path: "E:/Document/Ars/Elegantia" };
const project = { code: "El", name: "Elegantia", teamIds: [] };
const explicit = { ...LOCAL_ACTIO_ACCESS, repoPath: repo.repo_path, project: repo.project, projectId: "old-id" };
const other = { code: "Other", project: "Other", repo_path: "E:/Other" };
const mergeCases = [
  { configured: [], repositories: [repo], registered: [project] },
  { configured: [], repositories: [repo], registered: [{ ...project, code: "el" }] },
  { configured: [], repositories: [repo], registered: [] },
  { configured: [explicit], repositories: [repo], registered: [project] },
  { configured: [], repositories: [repo], registered: [{ ...project, teamIds: ["team"] }] },
  { configured: [], repositories: [repo], registered: [{ ...project, teamIds: ["a", "b"] }] },
  { configured: [explicit], repositories: [repo], registered: [{ ...project, teamIds: ["a", "b"] }] },
  { configured: [], repositories: [repo], registered: [project, project] },
  { configured: [], repositories: [repo, { ...repo, code: "Other" }], registered: [project, { ...project, code: "Other" }] },
  { configured: [], repositories: [repo, { ...repo, repo_path: "E:/other" }], registered: [project] },
  { configured: [], repositories: [other, repo], registered: [{ ...project, code: "Other", teamIds: ["a", "b"] }, { ...project, teamIds: ["team"] }], scope: { project: "ELEGANTIA" } },
  { configured: [], repositories: [other, repo], registered: [{ ...project, code: "Other", teamIds: ["a", "b"] }, { ...project, teamIds: ["team"] }], scope: { repoPath: "e:\\document\\ars\\elegantia\\" } },
  { configured: [], repositories: [other, repo], registered: [{ ...project, code: "Other", teamIds: ["a", "b"] }, { ...project, teamIds: ["team"] }], scope: { project: "Other" } },
  { configured: [{ ...explicit, project: "Configured name" }], repositories: [repo], registered: [{ ...project, teamIds: ["a", "b"] }], scope: { project: "Elegantia" } },
  { configured: [{ ...explicit, project: "Configured name" }], repositories: [repo], registered: [{ ...project, teamIds: ["a", "b"] }], scope: { repoPath: repo.repo_path } },
  { configured: [{ ...explicit, subsidiaryId: "s", teamId: "t" }], repositories: [repo], registered: [project] },
  { configured: [{ ...explicit, projectId: "El" }], repositories: [{ ...repo, repo_path: "E:/x" }], registered: [project] },
  { configured: [], repositories: [{ ...repo, repo_path: "E:\\Document\\Ars\\Elegantia\\" }, repo], registered: [project, { ...project, code: "X" }] },
];
out.merge = mergeCases.map((c) => {
  try { return { ...c, scope: c.scope ?? null, result: plain(mergeActioProjectBindings(c.configured, c.repositories, c.registered, c.scope)) }; }
  catch (e) { return { ...c, scope: c.scope ?? null, error: errorOf(e) }; }
});

const bearer = { ...explicit, authMode: "bearer", ownerId: "owner", tokenEnv: "ACTIO_TOKEN" };
const readerCases = [
  { configured: [bearer], repositories: [repo], registered_error: "Actio task identity mismatch", scope: null },
  { configured: [bearer], repositories: [repo], registered_error: "Actio task identity mismatch", scope: { project: "unconfigured" } },
  { configured: [], repositories: [repo], registered_error: "Actio task identity mismatch", scope: null },
  { configured: [], repositories: [repo], registered: [project, project], scope: { project: "Elegantia" } },
  { configured: [], repositories: [repo], registered: [project], scope: { project: "elegantia" } },
  { configured: [explicit], repositories: [repo], registered: [], scope: null },
];
out.reader = [];
for (const c of readerCases) {
  let called = 0;
  const read = createActioBindingReader({
    configured: () => c.configured, repositories: () => c.repositories,
    registered: async () => { called += 1; if (c.registered_error) throw new Error(c.registered_error); return c.registered; },
  });
  try { out.reader.push({ ...c, result: plain(await read(c.scope ?? undefined)), registered_called: called }); }
  catch (e) { out.reader.push({ ...c, error: errorOf(e), registered_called: called }); }
}

out.team_in_scope = [];
const teamBindings = [{ teamId: null }, { teamId: "a" }, { teamId: null, teamCandidates: ["a", "b"] }, { teamId: "a", teamCandidates: ["b"] }];
for (const b of teamBindings) {
  for (const t of [null, "a", "b", "c"]) {
    out.team_in_scope.push({ binding: b, task_team: t, in_scope: taskTeamInScope(b, t), late: lateBoundTeam(b, t) });
  }
}
out.select_team = [];
for (const b of teamBindings) {
  for (const requested of [undefined, null, "", "a", "b", "c"]) {
    const binding = { ...LOCAL, ...b };
    try { out.select_team.push({ binding, requested: requested ?? null, result: plain(selectActioTeam(binding, requested)) }); }
    catch (e) { out.select_team.push({ binding, requested: requested ?? null, error: errorOf(e), candidates: [...failureTeamCandidates(e)] }); }
  }
}

out.projects_list = [];
for (const body of [{ projects: [project] }, {}, { projects: [{}] }, { projects: [{ ...project, teamIds: null }] },
  { projects: [project, project] }, { projects: [{ code: "", name: "x", teamIds: [] }] },
  { projects: [{ ...project, teamIds: [""] }] }, { projects: [{ ...project, extra: true, teamIds: ["t"] }] }, null, []]) {
  try { out.projects_list.push({ body, result: plain(await listLocalActioProjects({ request: async () => body })) }); }
  catch (e) { out.projects_list.push({ body, error: errorOf(e) }); }
}

out.acting_for = [];
for (const requester of [null, { platform: "discord", userId: "42" }, { platform: "slack", userId: "a b\nc" },
  { platform: "slack", userId: "U_1-x" }, { platform: "discord", userId: "x".repeat(64) }, { platform: "discord", userId: "x".repeat(65) },
  { platform: "discord", userId: "" }]) {
  out.acting_for.push({ requester, headers: await withActingFor(requester, async () => actingForHeaders()) });
}

out.workflow_status = ["open", "in_progress", "blocked", "done", "cancelled"].map((s) => ({ remote: s, local: workflowStatus(s) }));

// ---- 運び口 (ActioTransport) ----
const RUNNING = { code: "actio", name: "actio", state: "running", port: 5175 };
const B = HQ;
const L = LOCAL;
// fetch の台本: 呼ばれた順に答える。{status, body} | {throw: "connect"|"timeout"|"other"}
function scriptedFetch(script, seen) {
  let index = 0;
  return async (url, init) => {
    seen.push({
      url, method: init.method, redirect: init.redirect,
      headers: Object.fromEntries(Object.entries(init.headers ?? {}).sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))),
      body: init.body ?? null,
    });
    const step = script[Math.min(index++, script.length - 1)];
    if (!step) throw new Error("script exhausted");
    if (step.throw === "connect") throw new TypeError("fetch failed", { cause: { code: "ECONNREFUSED" } });
    if (step.throw === "timeout") throw new TypeError("fetch failed", { cause: { code: "UND_ERR_HEADERS_TIMEOUT" } });
    if (step.throw === "other") throw new TypeError("private socket detail");
    return new Response(step.body, { status: step.status });
  };
}
const J = (v, status = 200) => ({ status, body: JSON.stringify(v) });
const ME = J({ id: "owner-1" });
const ME_LOCAL = J({ id: "actio-local", localMode: true, access: "loopback" });
const transportScenarios = [
  { name: "local team leader write", catalog: [RUNNING], fetch: [ME_LOCAL, J({ teams: [{ id: "team", role: "leader" }] }), J({ task: { id: "t1", teamId: "team" } })],
    calls: [{ binding: { ...L, teamId: "team" }, method: "POST", path: "/api/tasks", body: { teamId: "team" } }] },
  ...[[], [{ id: "other", role: "leader" }], [{ id: "team", role: "member" }]].map((teams, i) => ({
    name: `local team access denied ${i}`, catalog: [RUNNING], fetch: [ME_LOCAL, J({ teams })],
    calls: [{ binding: { ...L, teamId: "team" }, method: "POST", path: "/api/tasks", body: {} }] })),
  { name: "local team list invalid", catalog: [RUNNING], fetch: [ME_LOCAL, J({ teams: [{ id: 1 }] })],
    calls: [{ binding: { ...L, teamId: "team" }, method: "GET", path: "/api/tasks" }] },
  { name: "catalog endpoint wins", catalog: [{ ...RUNNING, port: 3000, catalog_snapshot: { port: 17880 } }], fetch: [ME_LOCAL, J({ task: { id: "t1" } })],
    calls: [{ binding: L, method: "POST", path: "/api/tasks", body: { title: "x" } }] },
  ...[{ id: "actio-local" }, { id: "actio-local", localMode: true, access: "cf-access" }, { id: "actio-local", localMode: false, access: "loopback" },
    { id: "anonymous", localMode: true, access: "loopback" }, [], null, "x"].map((identity, i) => ({
    name: `local identity denied ${i}`, catalog: [RUNNING], fetch: [J(identity)], calls: [{ binding: L, method: "POST", path: "/api/tasks", body: {} }] })),
  { name: "local mode is not bearer", catalog: [RUNNING], token: "token", fetch: [ME_LOCAL], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "invalid catalog port", catalog: [{ ...RUNNING, catalog_snapshot: { port: 0 } }], token: "token", fetch: [J({ service: "other" })],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "catalog port null", catalog: [{ ...RUNNING, catalog_snapshot: { port: null } }], token: "token", fetch: [J({ service: "other" })],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "bearer owner verified", catalog: [RUNNING], token: "token", fetch: [ME, J({ task: { id: "t1" } })],
    calls: [{ binding: B, method: "POST", path: "/api/tasks", body: { title: "x", note: "日本語" } }] },
  { name: "anonymous identity", catalog: [RUNNING], token: "token", fetch: [J({ id: "anonymous" })], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "blank credential", catalog: [RUNNING], token: "   ", fetch: [], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "missing credential", catalog: [RUNNING], fetch: [], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "invalid local binding", catalog: [RUNNING], fetch: [], calls: [{ binding: { ...L, ownerId: "owner-1" }, method: "GET", path: "/api/tasks" }] },
  { name: "stopped no liveness", catalog: [{ ...RUNNING, state: "stopped" }], token: "token", fetch: [{ throw: "connect" }],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "unregistered", catalog: [null], token: "token", fetch: [], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "catalog disagrees liveness answers", catalog: [RUNNING, { ...RUNNING, state: "unknown" }], token: "token",
    fetch: [ME, J({ tasks: [] }), J({ status: "ok", service: "actio" }), ME, J({ tasks: [1] })],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }, { binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "catalog drops endpoint", catalog: [RUNNING, { code: "actio", name: "actio", state: "stopped" }], token: "token",
    fetch: [ME, J({}), J({ status: "ok", service: "actio" }), ME, J({ ok: 1 })],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }, { binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "nothing answers as actio", catalog: [{ ...RUNNING, state: "stopped" }], token: "token", fetch: [J({ status: "ok", service: "other" })],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "liveness non-2xx", catalog: [{ ...RUNNING, state: "starting" }], token: "token", fetch: [J({ service: "actio" }, 503)],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "liveness invalid json", catalog: [{ ...RUNNING, state: "stopped" }], token: "token", fetch: [{ status: 200, body: "nope" }],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "lookup failed", catalog: ["throw"], token: "token", fetch: [], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "recent port reused then expires", catalog: [RUNNING, "throw"], token: "token", now: [1000, 61000, 661000],
    fetch: [ME, J({ a: 1 }), ME, J({ a: 2 })],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }, { binding: B, method: "GET", path: "/api/tasks" }, { binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "rejected status", catalog: [RUNNING], token: "token", fetch: [ME, J({ secret: "task body" }, 403)], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "post transport failure", catalog: [RUNNING], token: "token", fetch: [ME, { throw: "other" }], calls: [{ binding: B, method: "POST", path: "/api/tasks", body: {} }] },
  { name: "patch transport failure", catalog: [RUNNING], token: "token", fetch: [ME, { throw: "other" }], calls: [{ binding: B, method: "PATCH", path: "/api/tasks/x", body: {} }] },
  { name: "patch timeout", catalog: [RUNNING], token: "token", fetch: [ME, { throw: "timeout" }], calls: [{ binding: B, method: "PATCH", path: "/api/tasks/x", body: { status: "done" } }] },
  { name: "post rejected 503 not retried", catalog: [RUNNING], token: "token", fetch: [ME, J({}, 503), J({ task: {} })], calls: [{ binding: B, method: "POST", path: "/api/tasks", body: {} }] },
  { name: "post invalid json", catalog: [RUNNING], token: "token", fetch: [ME, { status: 200, body: "{" }], calls: [{ binding: B, method: "POST", path: "/api/tasks", body: {} }] },
  { name: "get connection failure", catalog: [RUNNING], token: "token", fetch: [ME, { throw: "other" }, { throw: "other" }], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "transient identity and 503", catalog: [RUNNING], token: "token", fetch: [{ throw: "connect" }, ME, J({ secret: "unavailable" }, 503), J({ tasks: [] })],
    calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "get timeout twice", catalog: [RUNNING], token: "token", fetch: [ME, { throw: "timeout" }, { throw: "timeout" }], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "get 502 then 500", catalog: [RUNNING], token: "token", fetch: [ME, J({}, 502), J({}, 500)], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "get 500 not retried", catalog: [RUNNING], token: "token", fetch: [ME, J({}, 500), J({})], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "get invalid json", catalog: [RUNNING], token: "token", fetch: [ME, { status: 200, body: "private invalid JSON" }], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "identity invalid json", catalog: [RUNNING], token: "token", fetch: [{ status: 200, body: "<html>" }], calls: [{ binding: B, method: "POST", path: "/api/tasks", body: {} }] },
  { name: "identity rejected 401", catalog: [RUNNING], token: "token", fetch: [J({ error: "x" }, 401)], calls: [{ binding: B, method: "GET", path: "/api/tasks" }] },
  { name: "acting for local write", catalog: [RUNNING], fetch: [ME_LOCAL, J({ task: { id: "t1" } }), ME_LOCAL, J({ tasks: [] })],
    calls: [{ binding: L, method: "POST", path: "/api/tasks", body: {}, requester: { platform: "discord", userId: "42" } },
      { binding: L, method: "GET", path: "/api/tasks", requester: { platform: "discord", userId: "42" } }] },
  { name: "acting for bearer write", catalog: [RUNNING], token: "token", fetch: [ME, J({ task: { id: "t1" } })],
    calls: [{ binding: B, method: "POST", path: "/api/tasks", body: {}, requester: { platform: "discord", userId: "42" } }] },
  { name: "acting for malformed requester", catalog: [RUNNING], fetch: [ME_LOCAL, J({ task: { id: "t1" } })],
    calls: [{ binding: L, method: "PATCH", path: "/api/tasks/t1", body: { a: null }, requester: { platform: "slack", userId: "a b" } }] },
  { name: "observed port when no catalog", catalog: [{ code: "actio", state: "running", port: 4000, catalog_snapshot: { cwd: "/x" } }], token: "token", fetch: [ME, J([])],
    calls: [{ binding: B, method: "GET", path: "/api/tasks?x=1" }] },
];
out.transport = [];
for (const scenario of transportScenarios) {
  const seen = [];
  const logs = [];
  let catalogIndex = 0;
  const catalog = {
    findService: async (code, timeoutMs) => {
      const step = scenario.catalog[Math.min(catalogIndex++, scenario.catalog.length - 1)];
      if (step === "throw") throw new Error("excubitor timeout");
      return step;
    },
  };
  let nowIndex = 0;
  const now = scenario.now ? () => scenario.now[Math.min(nowIndex++, scenario.now.length - 1)] : () => 1000;
  const transport = new ActioTransport(catalog, (name) => (name === "CONCORDIA_ACTIO_TASK_TOKEN" ? scenario.token : undefined),
    scriptedFetch(scenario.fetch, seen), 10_000, now, (message) => logs.push(message));
  const results = [];
  for (const call of scenario.calls) {
    const run = () => transport.request(call.binding, call.method, call.path, call.body);
    try {
      const value = call.requester ? await withActingFor(call.requester, run) : await run();
      results.push({ ok: plain(value) });
    } catch (e) { results.push({ error: errorOf(e) }); }
  }
  out.transport.push({ ...scenario, requests: seen, results, logs, catalog_calls: catalogIndex, now_calls: nowIndex });
}

// ---- 偽の運び口 (request を記録して台本で答える) ----
function fakeTransport(script) {
  const seen = [];
  let index = 0;
  return {
    seen,
    request: async (binding, method, path, body) => {
      seen.push({ binding: plain(binding), method, path, body: body === undefined ? null : plain(body) });
      const step = script[Math.min(index++, script.length - 1)];
      if (!step) throw new Error("script exhausted");
      if (step.error) throw new Error(step.error);
      return step.ok;
    },
  };
}

// ---- Gen5 の Actio の読み取り ----
const G = (o = {}) => ({ repoPath: "D:/LUDIARS/ICE", project: "ICE", projectId: "ICE", ownerId: "actio-local", authMode: "loopback",
  subsidiaryId: null, teamId: null, ...o });
const gtask = (id) => ({ id, title: `title ${id}`, status: "open", executorType: "ai", sprintId: "s1", updatedAt: "2026-12-13T00:00:00.000Z", extra: 1 });
out.gen5_select = [];
for (const [candidates, code] of [[[], "ICE"], [[G({ projectId: "other" })], "ICE"], [[G({ projectId: "x" }), G()], "ICE"],
  [[G({ teamId: "a" }), G({ teamId: "b" })], "ICE"], [[G(), G({ teamId: "b" })], "ICE"], [[G({ projectId: "a" }), G({ projectId: "b" })], "ICE"]]) {
  try {
    const chosen = selectGen5ActioBinding(candidates, code);
    out.gen5_select.push({ candidates, code, index: candidates.indexOf(chosen) });
  } catch (e) { out.gen5_select.push({ candidates, code, error_code: e.code, error: errorOf(e) }); }
}
out.gen5_query = [{ projectId: "P1", teamId: null }, { projectId: "P 1", teamId: "T1" }].map((b) => ({ binding: b, query: [...gen5ActioTaskQuery(b)] }));

const openScenarios = [
  { name: "maps tasks", bindings: [G({ projectId: "ice-actio" })], script: [{ ok: { tasks: [gtask("t1"), { id: "t2", title: "x", status: "blocked" }] } }] },
  { name: "odd optional fields", bindings: [G()], script: [{ ok: { tasks: [{ id: "t3", title: "", status: "in_progress", executorType: 5, sprintId: null, updatedAt: ["x"] }] } }] },
  { name: "truncated", bindings: [G()], max_pages: 2, script: [{ ok: { tasks: [gtask("t1")], nextCursor: "c1" } }, { ok: { tasks: [gtask("t2")], nextCursor: "c2" } }, { ok: { tasks: [gtask("t3")], nextCursor: "c3" } }] },
  { name: "exactly two pages", bindings: [G()], max_pages: 2, script: [{ ok: { tasks: [gtask("t1")], nextCursor: "c1" } }, { ok: { tasks: [gtask("t2")], nextCursor: null } }] },
  { name: "team query", bindings: [G({ teamId: "T" })], script: [{ ok: { tasks: [] } }] },
  { name: "down", bindings: [G()], script: [{ error: "Actio task service unavailable" }] },
  { name: "odd response", bindings: [G()], script: [{ ok: { items: [] } }] },
  { name: "bad item", bindings: [G()], script: [{ ok: { tasks: [{ id: "", title: "x", status: "open" }] } }] },
  { name: "ambiguous reader", bindings_error: "Actio project registration is ambiguous", script: [] },
  { name: "duplicate reader", bindings_error: "Duplicate Actio project ownership binding", script: [] },
  { name: "reader unavailable", bindings_error: "Actio task service unavailable", script: [] },
  { name: "missing binding", bindings: [], script: [] },
  { name: "ambiguous bindings", bindings: [G({ projectId: "a" }), G({ projectId: "b" })], script: [] },
];
out.gen5_open_tasks = [];
for (const s of openScenarios) {
  const transport = fakeTransport(s.script);
  const scopes = [];
  const reader = async (scope) => { scopes.push(scope); if (s.bindings_error) throw new Error(s.bindings_error); return s.bindings; };
  const source = new ActioGen5Tasks(transport, reader, s.max_pages);
  try {
    const result = await source.openTasks("ICE", "ICE name");
    out.gen5_open_tasks.push({ ...s, scopes, requests: transport.seen, result: plain(result) });
  } catch (e) { out.gen5_open_tasks.push({ ...s, scopes, requests: transport.seen, error_code: e.code ?? null, error: errorOf(e) }); }
}

// ---- Gen5 の Actio への書き込み ----
const PROJECT = (assignee = null) => ({ code: "ICE", name: "ICE name", repoPath: null,
  config: { conflux_project: "ICE", praeforma_project: "p", ux_sources: [], actio_assignee: assignee, replay: null } });
const writerScenarios = [
  { name: "created", project: PROJECT(), bindings: [G()], script: [{ ok: { task: { id: "t-1" } } }] },
  { name: "created flat id", project: PROJECT(), bindings: [G()], script: [{ ok: { id: "t-2" } }] },
  { name: "team assigns owner", project: PROJECT(), bindings: [G({ teamId: "T" })], script: [{ ok: { task: { id: "t-3" } } }] },
  { name: "configured assignee", project: PROJECT("human-1"), bindings: [G({ teamId: "T" })], script: [{ ok: { task: { id: "t-4" } } }] },
  { name: "bearer team no assignee", project: PROJECT(), bindings: [G({ teamId: "T", authMode: "bearer", ownerId: "o", tokenEnv: "X" })], script: [{ ok: { task: { id: "t-5" } } }] },
  { name: "no id", project: PROJECT(), bindings: [G()], script: [{ ok: { task: { id: "" } } }] },
  { name: "no body", project: PROJECT(), bindings: [G()], script: [{ ok: null }] },
  { name: "rejected 4xx", project: PROJECT(), bindings: [G()], script: [{ error: "Actio task request rejected (422)" }] },
  { name: "rejected 5xx", project: PROJECT(), bindings: [G()], script: [{ error: "Actio task request rejected (503)" }] },
  { name: "unknown outcome", project: PROJECT(), bindings: [G()], script: [{ error: "Actio task request outcome unknown; reconcile using the same task identity" }] },
  { name: "missing binding", project: PROJECT(), bindings: [], script: [] },
  { name: "ambiguous binding", project: PROJECT(), bindings: [G({ projectId: "a" }), G({ projectId: "b" })], script: [] },
  { name: "reader failed", project: PROJECT(), bindings_error: "Actio project registration is ambiguous", script: [] },
];
const WRITE_INPUT = { sourceRef: "gen5-adoption-abc", title: "採用: 案 B", description: "本文\n- x" };
out.gen5_writer = [];
for (const s of writerScenarios) {
  const transport = fakeTransport(s.script);
  const scopes = [];
  const writer = new ActioGen5TaskWriter(transport, async (scope) => { scopes.push(scope); if (s.bindings_error) throw new Error(s.bindings_error); return s.bindings; });
  const result = await writer.create(s.project, WRITE_INPUT);
  out.gen5_writer.push({ ...s, input: WRITE_INPUT, scopes, requests: transport.seen, result: plain(result) });
}

// ---- 採用のジョブ ----
const ORIGIN = { event_key: "cf:adoption:1", source: "cf", kind: "adoption", project_code: "ICE", target_key: "variant/1",
  origin: "human", summary: "案 B を採用", ref_url: "https://conflux.example/p/1" };
const adoptionScenarios = [
  { name: "done", origin: ORIGIN, attempts: 0, result: { ok: true, taskId: "t-1" } },
  { name: "done long summary", origin: { ...ORIGIN, summary: "長".repeat(250), target_key: null, ref_url: null }, attempts: 0, result: { ok: true, taskId: "t-9" } },
  { name: "done surrogate cut", origin: { ...ORIGIN, summary: "a".repeat(195) + "😀😀😀" }, attempts: 0, result: { ok: true, taskId: "t-8" } },
  { name: "no binding", origin: ORIGIN, attempts: 0, result: { ok: false, retryable: false, reason: "このプロジェクトの Actio の紐付けがありません" } },
  { name: "retry", origin: ORIGIN, attempts: 0, result: { ok: false, retryable: true, reason: "Actio に届きませんでした" } },
  { name: "retry later attempt", origin: ORIGIN, attempts: 4, result: { ok: false, retryable: true, reason: "Actio に届きませんでした" } },
  { name: "gives up", origin: ORIGIN, attempts: 9, result: { ok: false, retryable: true, reason: "x" } },
  { name: "origin missing", origin: null, attempts: 0, result: { ok: true, taskId: "t-1" } },
];
out.adoption = [];
for (const s of adoptionScenarios) {
  const records = [];
  const creates = [];
  const job = new Gen5AdoptionJob({
    ledger: { latestSummary: async () => null, hasEvent: async () => false, findEvent: async () => s.origin },
    writer: { record: async (input) => { records.push(input); return true; } },
    actio: { create: async (project, input) => { creates.push(input); return s.result; } },
  });
  const outcome = await job.run({ key: "adoption:x", kind: "adoption", project_code: "ICE", origin_key: "cf:adoption:1", state: "running",
    attempts: s.attempts, next_attempt_at: 0, payload: null, last_error: null }, PROJECT());
  const entry = { ...s, outcome: plain(outcome), records: plain(records), creates: plain(creates) };
  // C++ 版は UTF-8 で持つので、UTF-16 で切って残るサロゲートの片割れは U+FFFD になる (決定 37 の登録簿と同じ置き換え)。
  // 置き換えた場合は印を付ける
  const fixed = wellFormed(entry);
  out.adoption.push(JSON.stringify(fixed) === JSON.stringify(entry) ? entry : { ...fixed, lone_surrogate_replaced: true });
}

// ---- Conflux ----
out.conflux_tides = [];
for (const body of [[{ slug: "a", title: "A", status: "open" }, { title: "slug 無し" }], { tides: [{ slug: "b", closedAt: "2026-12-01" }] },
  { items: [{ slug: "c", state: "open", status: "x" }, { slug: "", title: "x" }, "str", null, { slug: 5 }, { slug: "d", closed_at: 1 }, { slug: "e", closedAt: "" }, { slug: "f", title: "" }] },
  { nope: true }, null, "x", { tides: {} }, { tides: [], items: [{ slug: "z" }] }, { tides: null, items: [{ slug: "z" }] }]) {
  try { out.conflux_tides.push({ body, result: parseConfluxTides(body) }); } catch (e) { out.conflux_tides.push({ body, error: errorOf(e) }); }
}
out.conflux_propose = [];
for (const [status, body] of [[201, {}], [200, {}], [409, { error: "variant_capacity_reached" }], [409, { error: "tide_closed" }],
  [422, { error: "conflux_flow_not_enabled" }], [503, null], [500, { error: "x" }], [409, null], [400, { error: "" }], [404, ["x"]], [302, {}]]) {
  try { out.conflux_propose.push({ status, body, result: proposeResult(status, body) }); } catch (e) { out.conflux_propose.push({ status, body, error: errorOf(e) }); }
}
out.conflux_target = [];
for (const [env, hook, mode] of [[{}, { base: "http://127.0.0.1:9", token: "tok" }, "solo"], [{}, null, "solo"],
  [{ CONFLUX_URL: "http://localhost:4351/" }, null, "solo"], [{}, null, "org"], [{}, { base: "https://cf.example.com", token: "tok" }, "org"],
  [{ CONFLUX_URL: "https://conflux.example.com" }, null, "solo"], [{ CONFLUX_URL: "http://10.0.0.5:4350" }, null, "solo"],
  [{ CONFLUX_URL: "  http://[::1]:4350//  " }, null, "solo"], [{ CONFLUX_URL: "http://u:p@127.0.0.1:1" }, null, "solo"],
  [{ CONFLUX_URL: "http://127.0.0.1:1/?x" }, null, "solo"], [{ CONFLUX_URL: "http://127.0.0.1:1/#x" }, null, "solo"],
  [{ CONFLUX_URL: "not a url" }, null, "solo"], [{ CONFLUX_URL: "http://LOCALHOST:80/a/" }, null, "solo"], [{ CONFLUX_URL: "   " }, null, "solo"]]) {
  try { out.conflux_target.push({ env, hook, mode, result: gen5ConfluxTarget(env, hook, mode) }); }
  catch (e) { out.conflux_target.push({ env, hook, mode, error: errorOf(e) }); }
}
// 宛先の hook 部分 (TS 版 readConfluxConfig の hook と URL の検査)
const { readConfluxConfig } = await load("conflux/config.ts");
out.conflux_hook = [];
for (const env of [{}, { CONFLUX_URL: "http://127.0.0.1:4350/" }, { CONFLUX_URL: "http://127.0.0.1:4350", CONFLUX_HOOK_TOKEN: " tok " },
  { CONFLUX_URL: "https://cf.example.com//", CONFLUX_HOOK_TOKEN: "t" }, { CONFLUX_URL: "http://cf.example.com", CONFLUX_HOOK_TOKEN: "t" },
  { CONFLUX_URL: "ftp://127.0.0.1", CONFLUX_HOOK_TOKEN: "t" }, { CONFLUX_URL: "http://localhost:1/x?y", CONFLUX_HOOK_TOKEN: "t" },
  { CONFLUX_HOOK_TOKEN: "t" }, { CONFLUX_URL: "https://cf.example.com/base/", CONFLUX_HOOK_TOKEN: "t" }, { CONFLUX_URL: "  ", CONFLUX_HOOK_TOKEN: "t" }]) {
  try { out.conflux_hook.push({ env, hook: readConfluxConfig(env).hook }); } catch (e) { out.conflux_hook.push({ env, error: errorOf(e) }); }
}
const confluxScenarios = [
  { name: "propose and close", target: { base: "http://127.0.0.1:1", token: "tok" }, responses: [{ status: 201, body: "{}" }, { status: 200, body: "{}" }],
    calls: [{ op: "propose", input: { proposalId: "p", projectCode: "ICE", title: "t", summary: "s", evidence: ["e"], targetTide: "a" } },
      { op: "closeTide", project: "ICE", slug: "old", reason: "理由" }] },
  { name: "open duplicate", target: { base: "http://127.0.0.1:1", token: "tok" }, responses: [{ status: 409, body: JSON.stringify({ error: "duplicate_tide" }) }],
    calls: [{ op: "openTide", project: "ICE", input: { slug: "a", title: "A", concept: "c" } }] },
  { name: "open rejected", target: { base: "http://127.0.0.1:1", token: null }, responses: [{ status: 422, body: JSON.stringify({ error: "bad" }) }, { status: 500, body: "x" }],
    calls: [{ op: "openTide", project: "I C/E", input: { slug: "a", title: "A", concept: "c" } }, { op: "openTide", project: "ICE", input: { slug: "b", title: "B", concept: "" } }] },
  { name: "tides", target: { base: "http://127.0.0.1:4350", token: null }, responses: [{ status: 200, body: JSON.stringify({ tides: [{ slug: "a", state: "open", title: "A" }] }) }, { status: 503, body: "" }, { status: 200, body: "not json" }],
    calls: [{ op: "tides", project: "ICE" }, { op: "tides", project: "ICE" }, { op: "tides", project: "ICE" }] },
  { name: "personal propose", target: { base: "http://127.0.0.1:4350", token: null }, responses: [{ status: 409, body: JSON.stringify({ error: "tide_closed" }) }, { status: 502, body: "" }],
    calls: [{ op: "propose", input: { proposalId: "p", projectCode: "ICE", title: "t", summary: "s", evidence: [], targetTide: "a" } },
      { op: "propose", input: { proposalId: "q", projectCode: "ICE", title: "t", summary: "s", evidence: [], targetTide: "a" } }] },
  { name: "close failure", target: { base: "http://127.0.0.1:1", token: "tok" }, responses: [{ status: 404, body: JSON.stringify({ error: "no_tide" }) }, { status: 500, body: "" }],
    calls: [{ op: "closeTide", project: "ICE", slug: "a/b", reason: "r" }, { op: "closeTide", project: "ICE", slug: "c", reason: "r" }] },
];
out.conflux_http = [];
for (const s of confluxScenarios) {
  const seen = [];
  let index = 0;
  const fetchImpl = async (url, init) => {
    seen.push({ url, method: init.method, redirect: init.redirect,
      headers: Object.fromEntries(Object.entries(init.headers ?? {}).sort(([a], [b]) => (a < b ? -1 : a > b ? 1 : 0))), body: init.body ?? null });
    const r = s.responses[Math.min(index++, s.responses.length - 1)];
    return new Response(r.body, { status: r.status });
  };
  const client = new HttpGen5Conflux(s.target, fetchImpl);
  const results = [];
  for (const call of s.calls) {
    try {
      const value = call.op === "propose" ? await client.propose(call.input)
        : call.op === "closeTide" ? await client.closeTide(call.project, call.slug, call.reason)
          : call.op === "openTide" ? await client.openTide(call.project, call.input) : await client.tides(call.project);
      results.push({ ok: value });
    } catch (e) { results.push({ error: errorOf(e) }); }
  }
  out.conflux_http.push({ ...s, requests: seen, results });
}

// ---- タスクの読み書き (ActioWorkflowClient の芯) ----
const V3 = "concordia.taskflow.v3";
const WB = { ...LOCAL, projectId: "P", repoPath: "/r", project: "R" };
const wtask = (o = {}) => ({ id: "t1", title: "T", description: "D", projectId: "P", ownerId: "actio-local", teamId: null, status: "open",
  source: V3, sourceRef: "ref", pluginId: V3, pluginPayload: { version: 3, kind: "k", memory_links: [] }, createdAt: "2026-12-01T00:00:00Z", ...o });
const clientScenarios = [
  { name: "list scoped", binding: WB, op: "list", script: [{ ok: { tasks: [wtask(), wtask({ id: "t2", status: "done" })] } }] },
  { name: "list skips other team of teamless", binding: WB, op: "list", script: [{ ok: { tasks: [wtask(), wtask({ id: "t2", teamId: "X" })] } }] },
  { name: "list refuses foreign owner", binding: WB, op: "list", script: [{ ok: { tasks: [wtask({ ownerId: "someone" })] } }] },
  { name: "list team binding query", binding: { ...WB, teamId: "T" }, op: "list", script: [{ ok: { tasks: [wtask({ teamId: "T" }), wtask({ id: "t3", teamId: null })] } }] },
  { name: "list invalid status", binding: WB, op: "list", script: [{ ok: { tasks: [wtask({ status: "weird" })] } }] },
  { name: "list two pages", binding: WB, op: "list", script: [{ ok: { tasks: [wtask()], nextCursor: "n" } }, { ok: { tasks: [wtask({ id: "t2" })] } }] },
  { name: "get late team binding", binding: { ...WB, teamId: "T" }, op: "get", id: "t 1/x", script: [{ ok: { task: wtask() } }, { ok: { task: wtask({ teamId: "T", assigneeId: "actio-local" }) } }] },
  { name: "get late team binding fails", binding: { ...WB, teamId: "T" }, op: "get", id: "t1", script: [{ ok: { task: wtask() } }, { error: "Actio task request rejected (500)" }] },
  { name: "get late team binding not applied", binding: { ...WB, teamId: "T" }, op: "get", id: "t1", script: [{ ok: { task: wtask() } }, { ok: { task: wtask() } }] },
  { name: "get no late binding", binding: WB, op: "get", id: "t1", script: [{ ok: { task: wtask() } }] },
  { name: "get invalid", binding: WB, op: "get", id: "t1", script: [{ ok: { tasks: [] } }] },
  { name: "get wrong source", binding: WB, op: "get", id: "t1", script: [{ ok: { task: wtask({ source: "other" }) } }] },
  { name: "create new", binding: WB, op: "create", input: { sourceRef: "work-1", title: "T", body: "B", kind: "k", memoryLinks: ["m"] },
    script: [{ ok: { tasks: [] } }, "echo-create"] },
  { name: "create new team", binding: { ...WB, teamId: "T" }, op: "create", input: { sourceRef: "work-1", title: "T", body: "B", kind: "k", memoryLinks: [], status: "delegated", dueAt: "2026-12-20", template: "tpl", issuedBySessionId: "s1" },
    script: [{ ok: { tasks: [] } }, "echo-create"] },
  { name: "create existing same", binding: WB, op: "create", input: { sourceRef: "work-1", title: "T", body: "D", kind: "k", memoryLinks: [] },
    script: ["existing-full"] },
  { name: "create existing summary", binding: WB, op: "create", input: { sourceRef: "work-1", title: "T", body: "D", kind: "k", memoryLinks: [] },
    script: ["existing-summary", "existing-get"] },
  { name: "create existing different", binding: WB, op: "create", input: { sourceRef: "work-1", title: "T2", body: "D", kind: "k", memoryLinks: [] },
    script: ["existing-full"] },
  { name: "create existing reuse", binding: WB, op: "create", input: { sourceRef: "work-1", title: "T2", body: "D", kind: "k", memoryLinks: [], reuseExisting: true },
    script: ["existing-full"] },
  { name: "create echo mismatch", binding: WB, op: "create", input: { sourceRef: "work-1", title: "T", body: "B", kind: "k", memoryLinks: [] },
    script: [{ ok: { tasks: [] } }, "echo-wrong-ref"] },
  { name: "create bad session meta", binding: WB, op: "create", input: { sourceRef: "work-1", title: "T", body: "B", kind: "k", memoryLinks: [] },
    script: [{ ok: { tasks: [] } }, "echo-session"] },
  { name: "set status", binding: WB, op: "set_status", id: "t1", status: "done", script: [{ ok: { task: wtask() } }, { ok: { task: wtask({ status: "done" }) } }] },
  { name: "set status pending", binding: WB, op: "set_status", id: "t1", status: "pending", script: [{ ok: { task: wtask() } }, { ok: { task: wtask({ status: "open" }) } }] },
  { name: "set status blocked", binding: WB, op: "set_status", id: "t1", status: "blocked", script: [{ ok: { task: wtask() } }, { ok: { task: wtask({ status: "blocked" }) } }] },
  { name: "set status not applied", binding: WB, op: "set_status", id: "t1", status: "delegated", script: [{ ok: { task: wtask() } }, { ok: { task: wtask({ status: "blocked" }) } }] },
  { name: "set status wrong id", binding: WB, op: "set_status", id: "t1", status: "done", script: [{ ok: { task: wtask() } }, { ok: { task: wtask({ id: "t9", status: "done" }) } }] },
];
const { createHash } = await import("node:crypto");
out.workflow_client = [];
for (const s of clientScenarios) {
  const seen = [];
  let index = 0;
  const sourceRef = s.input ? createHash("sha256").update(JSON.stringify([s.binding.projectId, s.binding.ownerId, s.binding.teamId, s.input.sourceRef])).digest("hex") : null;
  const transport = {
    request: async (binding, method, path, body) => {
      seen.push({ binding: plain(binding), method, path, body: body === undefined ? null : plain(body) });
      const step = s.script[Math.min(index++, s.script.length - 1)];
      if (step === "echo-create" || step === "echo-wrong-ref" || step === "echo-session") {
        const payload = step === "echo-session" ? { ...body.pluginPayload, working_session_id: "w" } : body.pluginPayload;
        return { task: { id: "new-1", title: body.title, description: body.description, projectId: body.projectId, ownerId: binding.ownerId,
          teamId: body.teamId, assigneeId: body.assigneeId ?? null, status: body.status, source: body.source,
          sourceRef: step === "echo-wrong-ref" ? "x" : body.sourceRef, pluginId: body.pluginId, pluginPayload: payload, createdAt: "2026-12-14T00:00:00Z" } };
      }
      if (step === "existing-full") return { tasks: [wtask({ sourceRef, id: "e1" })] };
      if (step === "existing-summary") { const t = wtask({ sourceRef, id: "e1" }); delete t.description; return { tasks: [t] }; }
      if (step === "existing-get") return { task: wtask({ sourceRef, id: "e1" }) };
      if (step.error) throw new Error(step.error);
      return step.ok;
    },
  };
  const client = new ActioWorkflowClient(transport);
  let result = null;
  let error = null;
  try {
    if (s.op === "list") result = await client.list(s.binding);
    else if (s.op === "get") result = await client.get(s.binding, s.id);
    else if (s.op === "create") result = await client.create(s.binding, s.input);
    else if (s.op === "set_status") result = await client.setStatus(s.binding, s.id, s.status);
  } catch (e) { error = errorOf(e); }
  out.workflow_client.push({ ...s, script: s.script, source_ref: sourceRef, requests: seen, result: plain(result), error });
}

process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
