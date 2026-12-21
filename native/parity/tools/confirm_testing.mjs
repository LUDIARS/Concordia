// P7f の突き合わせの期待値を TS 版で書き出す (計画の決定 42)。
//   node --experimental-transform-types --no-warnings native/parity/tools/confirm_testing.mjs > native/parity/fixtures/confirm_testing.json
// パッケージは入れない。hono・zod・discord.js などは ts-loader.mjs の代わりで通し、DB は node:sqlite に TS 版の移行を全部当てる。
// 動かすのは TS 版そのもの: 表の形 (confirm_runs・service_test_claims)・テストの占有の読み書き (TestingClaimsRepo)・
// /v1/testing と /v1/confirm の口・確認の状態機械 (ConfirmService) を本物の git の試しのリポ (confirm_repos.sh) と
// 偽の npm (PATH の先頭) と偽の Excubitor (呼ばれた順を記録) で・develop マージの取り込み・クローンの場所・ビルド・
// 確認待ちのカードの元 (confirmPendingItems)・Discord の /confirm・/ex-run・/ex-reboot。
// 時刻は Date.now を差し替えて決める。confirm_runs の id (randomUUID) は作った順に run-1, run-2 … と読み替える
// (C++ 版のテストも同じ順に同じ id を渡す)。試しのリポの場所は <ROOT> と書く。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";
import { execFileSync } from "node:child_process";
import { mkdtempSync, mkdirSync, readFileSync, rmSync, writeFileSync, existsSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { fileURLToPath } from "node:url";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
process.env.GIT_CONFIG_NOSYSTEM = "1";
process.env.GIT_CONFIG_GLOBAL = "/dev/null";
// Discord の作業列は console に書く。期待値は stdout に出すので、console は stderr へ寄せる
for (const level of ["log", "info", "warn", "debug"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const reposScript = fileURLToPath(new URL("./confirm_repos.sh", import.meta.url));

let NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
const realNow = Date.now;
Date.now = () => NOW_MS;

const schema = await load("db/schema.ts");
const { TestingClaimsRepo, TEST_CLAIM_TTL_SEC } = await load("db/testing-claims-repo.ts");
const { ConfirmRunsRepo } = await load("db/confirm-runs-repo.ts");
const { ConfirmService } = await load("release/confirm-service.ts");
const { intakeDevelopMerge } = await load("release/confirm-intake.ts");
const { ServiceMap } = await load("release/service-map.ts");
const { resolveClonePaths, repoNameFromOrigin, isSafeRepoName, isSafeRepoOrigin } = await load("release/clone-paths.ts");
const { createNpmInvocation } = await load("release/npm-runner.ts");
const { buildClone, hasBuildScript } = await load("release/build.ts");
const { testingRouter } = await load("api/testing.ts");
const { confirmRouter } = await load("api/confirm.ts");
const { confirmPendingItems } = await load("inbox/read-model.ts");
const { describeMojibakeRejection } = await load("shared/text-integrity.ts");
const { eventBus } = await load("events.ts");
const confirmCommand = (await load("discord/commands/confirm.ts")).default;
const { exRunCommand, exRebootCommand } = await load("discord/commands/excubitor.ts");
const { excubitorProjectCache } = await load("discord/excubitor-project-cache.ts");

// zod-lite の ZodError は flatten を持たない (読み込む側ごとに別の写しになるので、型を直に触れない)。口は 400 の本文に
// flatten() を入れるので、このツールの間だけ Error に空の形を足す (詳細の文面は zod-lite では作れないので、期待値は状態と
// error だけを持つ。詳細は C++ 版のテストで見る)
Object.defineProperty(Error.prototype, "flatten", { value() { return { formErrors: [], fieldErrors: {} }; }, configurable: true, writable: true });

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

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

// ---- 表の形 ----
{
  const db = freshDb();
  const table = (name) => ({
    sql: db.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?").get(name).sql,
    columns: db.prepare(`PRAGMA table_info(${name})`).all().map((c) => ({ ...c })),
    indexes: db.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = ? AND sql IS NOT NULL ORDER BY name").all(name).map((r) => ({ ...r })),
  });
  out.schema = { confirm_runs: table("confirm_runs"), service_test_claims: table("service_test_claims") };
}

// ---- テストの占有の読み書き (台本) ----
out.claims = { ttl_sec: TEST_CLAIM_TTL_SEC, steps: [] };
{
  const repo = new TestingClaimsRepo(dbPort(freshDb()));
  const N = 1_800_000_000;
  const step = async (op, args, fn) => {
    try { out.claims.steps.push({ op, args, result: plain(await fn()) }); } catch (e) { out.claims.steps.push({ op, args, error: errorOf(e) }); }
  };
  const claim = (input) => step("claim", input, () => repo.claim(input));
  const release = (session_id, service, now) => step("release", { session_id, service, now }, () => repo.release(session_id, service, now));
  const listActive = (now) => step("listActive", { now }, () => repo.listActive(now));
  const has = (session_id, now) => step("hasActiveClaim", { session_id, now }, () => repo.hasActiveClaim(session_id, now));
  await claim({ service: "concordia", session_id: "s1", note: "restart test", now: N });
  await listActive(N);
  await has("s1", N);
  await claim({ service: "concordia", session_id: "s2", branch: "feat/x", now: N + 5 });
  await claim({ service: "concordia", session_id: "s1", note: "new", now: N + 6 });
  await claim({ service: "memoria", session_id: "s3", branch: null, note: "", now: N + 7 });
  await listActive(N + 10);
  await release("s2", "concordia", N + 11);
  await release("s2", "concordia", N + 12);
  await claim({ service: "a", session_id: "s4", now: N + 20 });
  await claim({ service: "b", session_id: "s4", now: N + 21 });
  await release("s4", null, N + 22);
  await listActive(N + TEST_CLAIM_TTL_SEC + 6);
  await listActive(N + TEST_CLAIM_TTL_SEC + 7);
  await has("s1", N + TEST_CLAIM_TTL_SEC + 6);
  await has("s1", N + TEST_CLAIM_TTL_SEC + 7);
  await claim({ service: "concordia", session_id: "s5", now: N + TEST_CLAIM_TTL_SEC + 7 });
  await release("s1", null, N + TEST_CLAIM_TTL_SEC + 8);
  await step("listUnreleased", {}, () => repo.listUnreleased());
}

// ---- /v1/testing の口 (交通整備の文面は eventBus の session.inject から拾う) ----
const injects = [];
eventBus.on?.("session.inject", (event) => injects.push({ target: event.target_session_id, text: event.text }));
const originalEmit = eventBus.emit.bind(eventBus);
eventBus.emit = (event) => {
  if (event?.type === "session.inject") injects.push({ target: event.target_session_id, text: event.text });
  return originalEmit(event);
};
function route(router, method, path) {
  return router.routes.find((r) => r.method === method && r.path === path);
}
async function call(routeEntry, params, body) {
  const c = {
    req: { param: (name) => params[name], json: async () => { if (body === "<invalid>") throw new Error("bad json"); return body; }, query: () => undefined },
    json: (payload, status = 200) => ({ status, body: plain(payload) }),
  };
  try {
    return await routeEntry.handler(c);
  } catch (e) {
    return { status: 500, thrown: errorOf(e) };
  }
}
out.testing_route = [];
{
  const claims = new TestingClaimsRepo(dbPort(freshDb()));
  const sessions = { findSession: async () => null, appendEvent: async () => undefined };
  const router = testingRouter({ claims, sessions });
  const N = 1765681200;
  const steps = [
    ["GET", "/", undefined],
    ["POST", "/claim", { session_id: "s-1", service: "concordia", note: "日本語を含むテスト用のメモ" }],
    ["POST", "/claim", { session_id: "s-2", service: "concordia", branch: "feat/b" }],
    ["POST", "/claim", { session_id: "s-3", service: "concordia", branch: null, note: "" }],
    ["POST", "/claim", { session_id: "s-1", service: "memoria" }],
    ["GET", "/", undefined],
    ["POST", "/claim", { session_id: "s-9", service: "x", note: "test \uFFFD\uFFFD note" }],
    ["POST", "/claim", { session_id: "", service: "x" }],
    ["POST", "/claim", { session_id: "s", service: "" }],
    ["POST", "/claim", { session_id: "s", service: "a".repeat(65) }],
    ["POST", "/claim", { session_id: "s", service: "a".repeat(64) }],
    ["POST", "/claim", { session_id: "s", service: "x", branch: "b".repeat(201) }],
    ["POST", "/claim", { session_id: "s", service: "x", note: "n".repeat(501) }],
    ["POST", "/claim", { session_id: 1, service: "x" }],
    ["POST", "/claim", "<invalid>"],
    ["POST", "/claim", []],
    ["POST", "/release", { session_id: "s-2", service: "concordia" }],
    ["POST", "/release", { session_id: "s-1" }],
    ["POST", "/release", { session_id: "" }],
    ["POST", "/release", { session_id: "s", service: "" }],
    ["POST", "/release", "<invalid>"],
    ["GET", "/", undefined],
  ];
  let tick = 0;
  for (const [method, path, body] of steps) {
    NOW_MS = (N + tick) * 1000;
    tick += 1;
    injects.length = 0;
    const result = await call(route(router, method, path), {}, body);
    const entry = { method, path, body: body === undefined ? null : body, now_sec: N + tick - 1, status: result.status, injects: [...injects] };
    if (result.status === 400) entry.error = result.body?.error; else entry.response = result.body ?? null;
    out.testing_route.push(entry);
  }
  out.mojibake = { field: "note", value: "test \uFFFD\uFFFD note", message: describeMojibakeRejection("note", "test \uFFFD\uFFFD note") };
}

// ---- 確認の状態機械 (本物の git・偽の npm・偽の Excubitor) ----
const scratch = mkdtempSync(join(tmpdir(), "concordia-p7f-parity-"));
const npmDir = join(scratch, "bin");
execFileSync(reposScript, ["fake-npm", npmDir]);
process.env.PATH = `${npmDir}:${process.env.PATH}`;
const npmLog = join(scratch, "npm.log");
process.env.FAKE_NPM_LOG = npmLog;
const git = (cwd, ...args) => execFileSync("git", args, { cwd, encoding: "utf8" }).trim();

// 偽の Excubitor: control の順を記録し、決めた control を失敗させ、isAlive は台本どおりに答える
function makeExcubitor(spec) {
  const calls = [];
  let aliveIndex = 0;
  const client = {
    control: async (code, action) => {
      calls.push(`${action}:${code}`);
      const ok = !(spec.control_fails ?? []).includes(`${action}:${code}`);
      return { ok, action, exit_code: ok ? 0 : 1, stderr: ok ? "" : (spec.control_stderr ?? "boom") };
    },
    isAlive: async () => {
      const answers = spec.alive ?? [true];
      const a = answers[Math.min(aliveIndex, answers.length - 1)];
      aliveIndex += 1;
      if (a === "throw") throw new Error("probe failed");
      return a;
    },
  };
  return { client, calls, aliveCalls: () => aliveIndex };
}

// 台本: setup は試しのリポの作り方、runs は確認待ちの行、steps は順に打つ操作
const confirmScenarios = [
  { name: "happy_path", steps: [["start", "operator-a"], ["ok", "operator-b"], ["list"]] },
  { name: "start_control_fails", excubitor: { control_fails: ["start:concordia-develop"], control_stderr: "x".repeat(400) }, steps: [["start", "operator-a"]] },
  { name: "start_liveness_false", excubitor: { alive: [false] }, steps: [["start", "operator-a"]] },
  { name: "start_liveness_null", excubitor: { alive: [null] }, steps: [["start", "operator-a"]] },
  { name: "start_liveness_throw_then_true", excubitor: { alive: ["throw", null, true] }, steps: [["start", "operator-a"]] },
  { name: "build_fails", build: true, npm_fail: "tsc error", steps: [["start", "operator-a"], ["start", "operator-a"]] },
  { name: "build_runs", build: true, steps: [["start", "operator-a"]] },
  { name: "ok_same_principal", steps: [["start", "operator-a"], ["ok", "operator-a"]] },
  { name: "ok_diverged", steps: [["start", "operator-a"], ["diverge"], ["ok", "operator-b"]] },
  { name: "ok_develop_moved", steps: [["start", "operator-a"], ["advance"], ["ok", "operator-b"]] },
  { name: "ok_main_dirty", steps: [["start", "operator-a"], ["dirty_main"], ["ok", "operator-b"]] },
  { name: "ok_main_start_fails", excubitor: { control_fails: ["start:concordia"] }, steps: [["start", "operator-a"], ["ok", "operator-b"]] },
  { name: "ng_with_reason", steps: [["start", "operator-a"], ["ng", "表示が崩れる"], ["start", "operator-c"]] },
  { name: "ng_without_reason", steps: [["start", "operator-a"], ["ng", null]] },
  { name: "ng_not_confirming", steps: [["ng", null], ["ok", "operator-b"]] },
  { name: "no_runs", runs: [], steps: [["start", "operator-a"]] },
  { name: "no_develop_clone", no_develop: true, steps: [["start", "operator-a"]] },
  { name: "develop_dirty", steps: [["dirty_develop"], ["start", "operator-a"]] },
  { name: "two_runs", runs: [1, 2], steps: [["start", "operator-a"], ["ok", "operator-b"]] },
  { name: "other_service_untouched", runs: [1, { pr: 5, origin: "LUDIARS/Memoria", repo: "Memoria", service: "memoria" }], steps: [["start", "operator-a"], ["ok", "operator-b"], ["list"]] },
  { name: "task_complete", actio_refs: true, steps: [["start", "operator-a"], ["ok", "operator-b"]] },
  { name: "task_ref_missing", actio_store: true, steps: [["start", "operator-a"], ["ok", "operator-b"]] },
];
out.confirm = [];
for (const scenario of confirmScenarios) {
  const root = join(scratch, scenario.name);
  execFileSync(reposScript, ["init", root, ...(scenario.build ? ["build"] : [])]);
  if (scenario.no_develop) rmSync(join(root, "develop"), { recursive: true, force: true });
  const normalize = (value) => JSON.parse(JSON.stringify(value ?? null).split(root).join("<ROOT>"));
  const raw = freshDb();
  const repo = new ConfirmRunsRepo(dbPort(raw));
  const runSeeds = (scenario.runs ?? [1]).map((seed) => (typeof seed === "number"
    ? { pr: seed, origin: "LUDIARS/Concordia", repo: "Concordia", service: "concordia" } : seed));
  let t = Date.parse("2026-12-14T03:00:00.000Z");
  for (const seed of runSeeds) {
    NOW_MS = t; t += 1000;
    const { row } = await repo.createIfAbsent({ repo_origin: seed.origin, repo_name: seed.repo, service_code: seed.service, pr_number: seed.pr,
      pr_title: `実装 ${seed.pr}`, pr_url: `https://github.com/${seed.origin}/pull/${seed.pr}` });
    if (scenario.actio_refs) await repo.setActioTaskReference(row.id, `tasks/confirm-${seed.pr}.md`);
  }
  const ids = raw.prepare("SELECT id FROM confirm_runs ORDER BY rowid").all().map((r) => r.id);
  const relabel = (value) => {
    let text = JSON.stringify(normalize(value));
    ids.forEach((id, i) => { text = text.split(id).join(`run-${i + 1}`); });
    return JSON.parse(text);
  };
  const excubitor = makeExcubitor(scenario.excubitor ?? {});
  const taskCalls = [];
  const taskStore = scenario.actio_refs || scenario.actio_store
    ? { updateStatus: async (repoPath, reference, status, subsidiary) => { taskCalls.push({ repoPath, reference, status, subsidiary }); } }
    : undefined;
  const service = new ConfirmService({ repo, excubitor: excubitor.client, taskStore, resolveWorkspaceRoots: () => [root], sleep: async () => {} });
  writeFileSync(npmLog, "");
  if (scenario.npm_fail) process.env.FAKE_NPM_FAIL = scenario.npm_fail; else delete process.env.FAKE_NPM_FAIL;
  const steps = [];
  for (const [op, arg] of scenario.steps) {
    NOW_MS = t; t += 1000;
    if (op === "diverge" || op === "advance") { execFileSync(reposScript, [op, root]); steps.push({ op }); continue; }
    if (op === "dirty_main") { execFileSync(reposScript, ["dirty", join(root, "Concordia")]); steps.push({ op }); continue; }
    if (op === "dirty_develop") { execFileSync(reposScript, ["dirty", join(root, "develop", "Concordia")]); steps.push({ op }); continue; }
    const before = excubitor.calls.length;
    const aliveBefore = excubitor.aliveCalls();
    let result;
    try {
      result = op === "start" ? await service.start("concordia", arg)
        : op === "ok" ? await service.ok("concordia", arg)
        : op === "ng" ? await service.ng("concordia", arg ?? undefined)
        : await service.list();
      result = { result: relabel(result) };
    } catch (e) {
      result = { error: errorOf(e) };
    }
    steps.push({ op, arg: arg ?? null, now_ms: NOW_MS, ...result, calls: excubitor.calls.slice(before), alive_probes: excubitor.aliveCalls() - aliveBefore,
      rows: relabel(raw.prepare("SELECT * FROM confirm_runs ORDER BY rowid").all().map((r) => ({ ...r }))) });
  }
  const originMain = git(join(root, "origin.git"), "rev-parse", "main");
  const originDevelop = git(join(root, "origin.git"), "rev-parse", "develop");
  const mainHead = git(join(root, "Concordia"), "rev-parse", "HEAD");
  out.confirm.push({
    name: scenario.name, build: scenario.build === true, npm_fail: scenario.npm_fail ?? null, no_develop: scenario.no_develop === true,
    excubitor: scenario.excubitor ?? {}, runs: runSeeds, actio_refs: scenario.actio_refs === true, actio_store: scenario.actio_store === true || scenario.actio_refs === true,
    steps, task_calls: taskCalls,
    npm: readFileSync(npmLog, "utf8").split("\n").filter(Boolean),
    git: { origin_main: originMain, origin_develop: originDevelop, main_head: mainHead },
    cards: (await confirmPendingItems(dbPort(raw))).map((item) => relabel({ key: item.key, summary: item.summary, raised_at: item.raisedAt })),
  });
  rmSync(root, { recursive: true, force: true });
}
delete process.env.FAKE_NPM_FAIL;

// ---- /v1/confirm の口 (占有を通す) と Discord の /confirm ----
{
  const root = join(scratch, "route");
  execFileSync(reposScript, ["init", root]);
  const raw = freshDb();
  const repo = new ConfirmRunsRepo(dbPort(raw));
  NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
  await repo.createIfAbsent({ repo_origin: "LUDIARS/Concordia", repo_name: "Concordia", service_code: "concordia", pr_number: 7,
    pr_title: "画面の修正", pr_url: null });
  NOW_MS += 1000;
  await repo.createIfAbsent({ repo_origin: "LUDIARS/Notes", repo_name: "Notes", service_code: null, pr_number: 3, pr_title: "文書" });
  const ids = raw.prepare("SELECT id FROM confirm_runs ORDER BY rowid").all().map((r) => r.id);
  const relabel = (value) => {
    let text = JSON.stringify(value ?? null).split(root).join("<ROOT>");
    ids.forEach((id, i) => { text = text.split(id).join(`run-${i + 1}`); });
    return JSON.parse(text);
  };
  const excubitor = makeExcubitor({});
  const claimsRaw = freshDb();
  const testingClaims = new TestingClaimsRepo(dbPort(claimsRaw));
  const service = new ConfirmService({ repo, excubitor: excubitor.client, resolveWorkspaceRoots: () => [root], sleep: async () => {} });
  const router = confirmRouter({ service, testingClaims });
  const claimRows = () => claimsRaw.prepare("SELECT * FROM service_test_claims ORDER BY id").all().map((r) => ({ ...r }));
  out.confirm_route = [];
  const routeSteps = [
    ["GET", "/", null, undefined],
    ["POST", "/:action{start|ok|ng}", "start", { service: "concordia", session_id: "discord:u1" }],
    ["POST", "/:action{start|ok|ng}", "ok", { service: "concordia" }],
    ["POST", "/:action{start|ok|ng}", "ok", { service: "concordia", session_id: "discord:u2" }],
    ["POST", "/:action{start|ok|ng}", "ng", { service: "concordia", reason: "r" }],
    ["POST", "/:action{start|ok|ng}", "start", { service: "" }],
    ["POST", "/:action{start|ok|ng}", "start", { service: "a".repeat(65) }],
    ["POST", "/:action{start|ok|ng}", "start", { service: "x", session_id: "s".repeat(121) }],
    ["POST", "/:action{start|ok|ng}", "ng", { service: "x", reason: "r".repeat(501) }],
    ["POST", "/:action{start|ok|ng}", "start", "<invalid>"],
    ["GET", "/", null, undefined],
  ];
  let t = Date.parse("2026-12-14T03:10:00.000Z");
  for (const [method, path, action, body] of routeSteps) {
    NOW_MS = t; t += 1000;
    const before = excubitor.calls.length;
    const result = await call(route(router, method, path), { action }, body);
    const entry = { method, action, body: body === undefined ? null : body, now_ms: NOW_MS, status: result.status, calls: excubitor.calls.slice(before), claims: claimRows() };
    if (result.status === 400) entry.error = result.body?.error; else entry.response = relabel(result.body ?? null);
    out.confirm_route.push(entry);
  }

  // Discord の /confirm: 口を fetch で呼ぶ (callConcordia)。同じ DB の続きで打つ
  globalThis.fetch = async (url, init) => {
    const u = new URL(url);
    const tail = u.pathname.replace(/^\/v1\/confirm/, "") || "/";
    const body = init?.body ? JSON.parse(init.body) : undefined;
    const res = init?.method === "POST"
      ? await call(route(router, "POST", "/:action{start|ok|ng}"), { action: tail.slice(1) }, body)
      : await call(route(router, "GET", "/"), {}, undefined);
    return new Response(JSON.stringify(res.body ?? {}), { status: res.status, headers: { "content-type": "application/json" } });
  };
  async function runConfirm(sub, options, userId) {
    let deferred = null;
    let reply = null;
    const interaction = {
      user: { id: userId },
      options: { getSubcommand: () => sub, getString: (name) => options[name] ?? null },
      deferReply: async (payload) => { deferred = payload ?? null; },
      editReply: async (payload) => { reply = payload; },
    };
    await confirmCommand.execute(interaction, { concordiaUrl: "http://127.0.0.1:1" });
    return { deferred, reply: relabel(reply) };
  }
  // 口の台本で確認は済んだので、/confirm 用にもう 1 件積む
  NOW_MS = t; t += 1000;
  await repo.createIfAbsent({ repo_origin: "LUDIARS/Concordia", repo_name: "Concordia", service_code: "concordia", pr_number: 8,
    pr_title: "続きの修正", pr_url: "https://github.com/LUDIARS/Concordia/pull/8" });
  ids.push(...raw.prepare("SELECT id FROM confirm_runs ORDER BY rowid").all().map((r) => r.id).filter((id) => !ids.includes(id)));
  out.confirm_command = [];
  for (const [sub, options, userId] of [
    ["list", {}, "u1"],
    ["start", { service: "concordia" }, "u1"],
    ["list", {}, "u1"],
    ["ok", { service: "concordia" }, "u1"],
    ["ng", { service: "concordia", reason: "やめる" }, "u1"],
    ["start", { service: "concordia" }, "u3"],
    ["ok", { service: "concordia" }, "u4"],
    ["list", {}, "u4"],
    ["start", { service: "nothing" }, "u4"],
  ]) {
    NOW_MS = t; t += 1000;
    out.confirm_command.push({ sub, options, user_id: userId, now_ms: NOW_MS, ...(await runConfirm(sub, options, userId)) });
  }
  // 一覧の文面 (長いもの・起動なし)
  const views = (n) => Array.from({ length: n }, (_, i) => ({ repo_name: `Repo${i}`, service_code: i % 3 === 0 ? null : `svc-${i}`, pr_number: i + 1,
    pr_title: `題名 ${"あ".repeat(30)} ${i}`, status: i % 2 === 0 ? "pending" : "confirming" }));
  out.confirm_list_render = [];
  for (const confirms of [[], views(1), views(5), views(60)]) {
    globalThis.fetch = async () => new Response(JSON.stringify({ confirms }), { status: 200 });
    out.confirm_list_render.push({ confirms, reply: (await runConfirm("list", {}, "u")).reply });
  }
  globalThis.fetch = async () => new Response(JSON.stringify({ error: "workflow_disabled" }), { status: 409 });
  out.confirm_list_render.push({ status: 409, body: { error: "workflow_disabled" }, reply: (await runConfirm("list", {}, "u")).reply });
  out.confirm_action_errors = [];
  for (const [status, body] of [[409, { error: "workflow_disabled" }], [400, { error: "invalid_body" }], [500, { message: "boom" }], [503, {}]]) {
    globalThis.fetch = async () => new Response(JSON.stringify(body), { status });
    out.confirm_action_errors.push({ status, body, reply: (await runConfirm("ng", { service: "x" }, "u")).reply });
  }
  rmSync(root, { recursive: true, force: true });
}

// ---- develop マージの取り込み・サービスの対応表 ----
out.intake = [];
{
  const raw = freshDb();
  const repo = new ConfirmRunsRepo(dbPort(raw));
  const created = [];
  const taskStore = {
    create: async (input) => { created.push(plain(input)); return { path: `tasks/${input.sourceRef.replace(/[^A-Za-z0-9]/g, "-")}.md` }; },
  };
  const codes = { concordia: "concordia", memoria: "memoria-server" };
  const deps = { repo, taskStore, resolveServiceCode: async (name) => codes[name.toLowerCase()] ?? null };
  const events = [
    { repo_origin: "LUDIARS/Concordia", pr_number: 10, pr_title: "画面", pr_url: "https://github.com/LUDIARS/Concordia/pull/10" },
    { repo_origin: "LUDIARS/Concordia", pr_number: 10, pr_title: "画面 (再観測)", pr_url: null },
    { repo_origin: "LUDIARS/Notes", pr_number: 2, pr_title: "文書", pr_url: null },
    { repo_origin: "LUDIARS/Memoria", pr_number: 4, pr_title: "記憶", pr_url: "https://github.com/LUDIARS/Memoria/pull/4" },
  ];
  let t = Date.parse("2026-12-14T04:00:00.000Z");
  for (const event of events) {
    NOW_MS = t; t += 1000;
    const before = created.length;
    let result;
    try { result = plain(await intakeDevelopMerge(deps, event)); } catch (e) { result = { error: errorOf(e) }; }
    const ids = raw.prepare("SELECT id FROM confirm_runs ORDER BY rowid").all().map((r) => r.id);
    let text = JSON.stringify(result);
    ids.forEach((id, i) => { text = text.split(id).join(`run-${i + 1}`); });
    out.intake.push({ event, now_ms: NOW_MS, result: JSON.parse(text), tasks: created.slice(before) });
  }
  // 取り込みの途中で Actio が落ちた: 行は残り、次の観測で作り直す
  const raw2 = freshDb();
  const repo2 = new ConfirmRunsRepo(dbPort(raw2));
  let fail = true;
  const flaky = { create: async (input) => { if (fail) throw new Error("actio down"); return { path: "tasks/retry.md" }; } };
  const deps2 = { repo: repo2, taskStore: flaky, resolveServiceCode: async () => "concordia" };
  const event = events[0];
  out.intake_retry = [];
  for (const attempt of [1, 2, 3]) {
    NOW_MS = t; t += 1000;
    if (attempt === 2) fail = false;
    let result;
    try { result = plain(await intakeDevelopMerge(deps2, event)); } catch (e) { result = { error: errorOf(e) }; }
    const ids = raw2.prepare("SELECT id FROM confirm_runs ORDER BY rowid").all().map((r) => r.id);
    let text = JSON.stringify(result);
    ids.forEach((id, i) => { text = text.split(id).join(`run-${i + 1}`); });
    out.intake_retry.push({ attempt, now_ms: NOW_MS, result: JSON.parse(text) });
  }
}
{
  let listCalls = 0;
  let mode = "ok";
  const services = [
    { code: "concordia", catalog_snapshot: { cwd: "E:/Document/Ars/Concordia/" } },
    { code: "concordia-develop", catalog_snapshot: { cwd: "E:/Document/Ars/develop/Concordia" } },
    { code: "memoria-server", catalog_snapshot: { cwd: "/srv/Memoria/./" } },
    { code: "memoria-dup", catalog_snapshot: { cwd: "/other/memoria" } },
    { code: "nocwd", catalog_snapshot: {} },
    { code: "nosnap" },
    { code: "trail", catalog_snapshot: { cwd: "/a/b/Trail//" } },
  ];
  let now = 1000;
  const map = new ServiceMap({ excubitor: { listServices: async () => { listCalls += 1; if (mode === "throw") throw new Error("down"); return services; } }, now: () => now });
  out.service_map = { services, lookups: [] };
  for (const [name, at, m] of [["Concordia", 1000, "ok"], ["memoria", 1000, "ok"], ["trail", 1000, "ok"], ["nocwd", 1000, "ok"], ["concordia-develop", 1000, "ok"],
    ["develop", 1000, "ok"], ["Concordia", 61000, "throw"], ["Concordia", 61001, "ok"]]) {
    now = at; mode = m;
    const before = listCalls;
    out.service_map.lookups.push({ name, now: at, mode: m, result: await map.resolve(name), listed: listCalls - before });
  }
}

// ---- クローンの場所・npm・ビルド ----
{
  const root = join(scratch, "paths");
  for (const p of ["a/Concordia/.git", "b/Concordia/.git", "b/develop/Concordia/.git", "a/develop/Memoria/.git", "b/Memoria/.git", "a/Plain", "a/develop/Plain"]) mkdirSync(join(root, p), { recursive: true });
  writeFileSync(join(root, "a", "Loose"), "x");
  const roots = [join(root, "a"), join(root, "b"), join(root, "missing")];
  out.clone_paths = [];
  for (const name of ["Concordia", "Memoria", "Plain", "Nothing", "Loose"]) {
    out.clone_paths.push({ name, result: JSON.parse(JSON.stringify(await resolveClonePaths(name, roots)).split(root).join("<ROOT>")) });
  }
  out.clone_paths_roots = ["<ROOT>/a", "<ROOT>/b", "<ROOT>/missing"];
  out.repo_names = ["LUDIARS/Concordia", "Concordia", "a/b/c", "", "x/", "/y"].map((input) => ({ input, result: repoNameFromOrigin(input) }));
  out.safe_names = ["Concordia", "", ".", "..", "a/b", "a\\b", "a:b", "a\0b", "x".repeat(200), "x".repeat(201), "日本語", " sp "].map((input) => ({
    input, name: isSafeRepoName(input), origin: isSafeRepoOrigin(input),
  }));
  out.safe_origins = ["LUDIARS/Concordia", "a/b/c", "/x", "x/", "a/..", "ok/fine", ""].map((input) => ({ input, result: isSafeRepoOrigin(input) }));
  out.npm_invocation = [];
  for (const [args, platform, env] of [[["ci"], "linux", {}], [["run", "build"], "win32", { ComSpec: "C:\\Windows\\system32\\cmd.exe" }],
    [["ci"], "win32", { COMSPEC: "C:\\cmd.exe" }], [["ci"], "win32", { ComSpec: "A", COMSPEC: "B" }], [["ci"], "win32", {}], [[], "darwin", {}]]) {
    try { out.npm_invocation.push({ args, platform, env, result: createNpmInvocation(args, platform, env) }); }
    catch (e) { out.npm_invocation.push({ args, platform, env, error: errorOf(e) }); }
  }
  out.build_script = [];
  const pkgDir = join(scratch, "pkg");
  for (const content of [null, "{", "[]", "{}", '{"scripts":{}}', '{"scripts":{"build":""}}', '{"scripts":{"build":"  "}}', '{"scripts":{"build":1}}',
    '{"scripts":{"build":"tsc"}}', '{"scripts":null}', "null"]) {
    rmSync(pkgDir, { recursive: true, force: true });
    mkdirSync(pkgDir, { recursive: true });
    if (content !== null) writeFileSync(join(pkgDir, "package.json"), content);
    out.build_script.push({ content, result: await hasBuildScript(pkgDir) });
  }
  writeFileSync(join(pkgDir, "package.json"), '{"scripts":{"build":"tsc"}}');
  out.build = [];
  const long = Array.from({ length: 400 }, (_, i) => `行${i}`).join("\n");
  for (const [name, failure] of [["ok", null], ["stderr", { at: "run build", stderr: "  tsc error\n" }], ["message", { at: "ci", message: "Command failed: npm ci" }],
    ["empty", { at: "ci" }], ["blank_stderr", { at: "ci", stderr: "", message: " m " }], ["long", { at: "run build", stderr: long }]]) {
    const runs = [];
    const runner = async (cwd, args, timeoutMs) => {
      runs.push({ args: [...args], timeout_ms: timeoutMs });
      if (failure && args.join(" ") === failure.at) {
        const e = new Error(failure.message ?? "");
        if (failure.message === undefined) e.message = "";
        if (failure.stderr !== undefined) e.stderr = failure.stderr;
        throw e;
      }
    };
    out.build.push({ name, failure, result: await buildClone(pkgDir, runner), runs });
  }
  out.build_skip = await buildClone(join(scratch, "nowhere"), async () => { throw new Error("never"); });
}

// ---- Discord の /ex-run と /ex-reboot (偽の Excubitor を fetch で答える) ----
{
  const projects = [
    { project_code: "zeta", project_name: "Zeta", components: [{ code: "zeta-web", name: "web", runtime: "node", state: "stopped" }] },
    { project_code: "ars", project_name: "Concordia", components: [
      { code: "concordia", name: "cc", runtime: "node", state: "running" },
      { code: "concordia-develop", name: "dev", runtime: "node", state: "stopped", disabled: true },
      { code: "ars-docker", name: "docker", runtime: "docker", state: "stopped" },
      { code: "ars-monitor", name: "mon", runtime: "node", state: "stopped", monitor_only: true },
      { code: "ars-static", name: "static", runtime: "static", state: "stopped" },
      { code: "ars-app", name: "app", runtime: "app", state: "healthy" },
      { code: "ars-norun", name: "norun", state: "stopped" },
    ] },
    { project_code: "Alpha", project_name: "alpha-name", components: [{ code: "alpha", name: "a", runtime: "dev-process-md", state: "stopped" }] },
    { project_code: "idle", project_name: "Idle", components: [{ code: "idle-1", name: "i", runtime: "docker-compose", state: "running" }] },
    { project_code: "bad", components: [{ code: "" }, { name: "nocode" }, "junk"] },
    "junk",
    { project_name: "no code" },
  ];
  out.ex = { projects, runs: [] };
  const controls = { "zeta-web": { status: 200, body: { ok: true, action: "start", stdout: "  started\n\tzeta  " } },
    "ars-docker": { status: 500, body: { ok: false, action: "start", stderr: "docker failed " + "z".repeat(300) } },
    concordia: { status: 200, body: { ok: true, action: "restart", command: "npm start" } },
    "ars-app": { status: 404, body: {} },
    alpha: { status: 0 },
    "ars-norun": { status: 200, body: null } };
  let controlCalls = [];
  globalThis.fetch = async (url, init) => {
    const u = new URL(url);
    if (u.pathname === "/api/v1/projects") return new Response(JSON.stringify({ projects }), { status: 200 });
    const m = /^\/api\/v1\/services\/([^/]+)\/control$/.exec(u.pathname);
    const code = decodeURIComponent(m[1]);
    controlCalls.push({ code, body: JSON.parse(init.body), actor: init.headers["x-concordia-actor"] });
    const answer = controls[code] ?? { status: 200, body: { ok: true, action: JSON.parse(init.body).action } };
    if (answer.status === 0) throw new Error("connect ECONNREFUSED");
    return new Response(answer.body === null ? "" : JSON.stringify(answer.body), { status: answer.status });
  };
  const log = { info: () => undefined, warn: () => undefined, error: () => undefined };
  for (const [command, name, project] of [[exRunCommand, "ex-run", "zeta"], [exRunCommand, "ex-run", "ARS"], [exRebootCommand, "ex-reboot", "concordia"],
    [exRunCommand, "ex-run", "alpha-name"], [exRunCommand, "ex-run", " idle "], [exRebootCommand, "ex-reboot", "idle"], [exRunCommand, "ex-run", "missing"],
    [exRunCommand, "ex-run", "bad"]]) {
    excubitorProjectCache.clear();
    controlCalls = [];
    const replies = [];
    let deferred = null;
    const interaction = {
      user: { id: "owner-1" }, guildId: "g", channelId: "c",
      options: { getString: () => project },
      deferReply: async (payload) => { deferred = payload ?? null; },
      editReply: async (payload) => { replies.push(payload.content); },
    };
    await command.execute(interaction, { log });
    await sleep(100);
    out.ex.runs.push({ name, project, deferred, replies, controls: controlCalls });
  }
  out.ex.controls = controls;
}

// Discord のコマンドの名前と説明 (discord.js は代わりで通しているので TS の元の文から抜き出す)
const builderText = (file) => [...readFileSync(new URL(file, src), "utf8").matchAll(/\.(setName|setDescription|setRequired|setAutocomplete)\(("(?:[^"\\]|\\.)*"|true|false)\)/g)]
  .map((m) => [m[1], JSON.parse(m[2])]);
out.definitions = { confirm: builderText("discord/commands/confirm.ts"), excubitor: builderText("discord/commands/excubitor.ts") };

rmSync(scratch, { recursive: true, force: true });
delete Error.prototype.flatten;
Date.now = realNow;
const fixture = { note: "TS 版 (src/) で書き出した P7f の期待値。native/parity/tools/confirm_testing.mjs で作り直す", ...out };
process.stdout.write(`${JSON.stringify(fixture, null, 1)}\n`);
process.exit(0);
