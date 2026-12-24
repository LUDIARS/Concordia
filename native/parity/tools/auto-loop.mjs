// オートループ (作業を選んで渡し続けるループ) の期待値を TS 版で書き出す (計画の決定 82)。
//   ZOD_DIR=<zod の場所> YAML_DIR=<js-yaml の場所> node --experimental-transform-types --no-warnings native/parity/tools/auto-loop.mjs > native/parity/fixtures/auto-loop.json
// 動かすのは TS 版そのもの: src/auto-loop/{policy,scope-policy,stampede-policy,status-policy,status,repository,tick,stampede-confirmation}.ts・src/api/auto-loop.ts・src/discord/auto-loop.ts。
// 委託・点検・質問は偽物で、選んだ順と、人に聞いた作業を照らす。DB は node:sqlite。Actio・Discord・AI へは繋がない。
import crypto from "node:crypto";
import { register, syncBuiltinESMExports } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
const start = Date.parse("2026-12-24T00:00:00.000Z");
let now = start;
Date.now = () => now;
let serial = 0;
crypto.randomUUID = () => `00000000-0000-4000-8000-${String(++serial).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR, yamlDir: process.env.YAML_DIR } });

// hono-call の応答は { status, body } なので、口の中の instanceof Response をそれに合わせる
globalThis.Response = class { static [Symbol.hasInstance](value) { return typeof value === "object" && value !== null && "status" in value && "body" in value; } };

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const policy = await load("auto-loop/policy.ts");
const scope = await load("auto-loop/scope-policy.ts");
const stampedePolicy = await load("auto-loop/stampede-policy.ts");
const statusPolicy = await load("auto-loop/status-policy.ts");
const { createAutoLoopStatus } = await load("auto-loop/status.ts");
const { AutoLoopRepository } = await load("auto-loop/repository.ts");
const { AutoLoopTick } = await load("auto-loop/tick.ts");
const { StampedeConfirmation } = await load("auto-loop/stampede-confirmation.ts");
const { autoLoopRouter } = await load("api/auto-loop.ts");
const { autoLoopCommand } = await load("discord/auto-loop.ts");
const { actioTaskRevision } = await load("taskflow/actio-task-revision.ts");

const refs = (rows) => rows.map((row) => row.reference);
const task = (reference, fields = {}) => ({ reference, project: "Cc", title: reference, repoPath: "/cc", status: "pending", priority: null, createdAt: "2026-12-01T00:00:00Z", category: null, assigned: false, ...fields });

// ---- 選び方 ----
const pool = [
  task("actio:m1", { priority: "medium", createdAt: "2026-12-03T00:00:00Z" }), task("actio:m0", { priority: "medium", createdAt: "2026-12-02T09:00:00+09:00" }), task("actio:h", { priority: "high", createdAt: "2026-12-09T00:00:00Z" }),
  task("actio:u", { priority: "urgent", createdAt: "2026-12-08T00:00:00Z" }), task("actio:c", { priority: "critical", createdAt: "2026-12-08T00:00:00.500Z" }), task("actio:l", { priority: "low", createdAt: "2026-11-01T00:00:00Z" }),
  task("actio:none", { createdAt: "2026-10-01" }), task("actio:odd", { priority: "HIGH", createdAt: "2026-09-01T00:00:00Z" }), task("actio:done", { status: "done", priority: "high" }), task("actio:running", { status: "delegated", priority: "high" }),
  task("actio:check", { title: "[確認] Concordia #42", priority: "high" }), task("actio:check2", { title: " [確認] 頭が空白", priority: "high", createdAt: "2026-12-10T00:00:00Z" }), task("actio:taken", { assigned: true, priority: "medium", createdAt: "2026-12-04T00:00:00Z" }),
  task("actio:ai", { project: "Ai", priority: "high", createdAt: "2026-12-01T00:00:00Z" }), task("actio:ai-label", { project: "Ai", category: "other,　Practice ,Practice", createdAt: "2026-12-05T00:00:00Z" }),
  task("actio:ai-case", { project: "Ai", category: "practice" }), task("actio:both", { category: "Practice", priority: "low", createdAt: "2026-11-01T00:00:00Z" }), task("actio:a-same", { project: "Xx", category: "運用 / 改善", createdAt: "2026-12-05T00:00:00Z" }),
];
const scopes = [[["Cc"], []], [[], ["Practice"]], [["Cc"], ["Practice"]], [["Ai", "Xx"], []], [[], ["運用 / 改善", "practice"]], [[], []], [["Cc", "Ai", "Xx"], ["Practice"]]];
const broken = task("actio:broken", { createdAt: "not a date", priority: "high" });
const order = {
  pool,
  normal: scopes.map(([projects, categories]) => ({ projects, categories, order: refs(policy.orderCandidates(pool, new Set(projects), new Set(categories))) })),
  stampede: refs(stampedePolicy.orderStampedeCandidates([...pool, broken])),
  broken,
  labels: [null, "", "One,Two,One", " a , b,,a ", "　全角　,x\t", ","].map((category) => ({ category, labels: scope.categoryLabels(category) })),
  label: ["One", " One ", "", "  ", "a,b", "a\0b", "運用 / 改善"].map((value) => ({ value, label: scope.categoryLabel(value) })),
  limits: [[true, 3], [false, 3], [false, 9], [true, 9]].map(([on, configured]) => ({ on, configured, limit: stampedePolicy.autoLoopLimit(on, configured) })),
  // bootstrap/auto-loop.ts の limit と同じ読み方
  configured: [null, "", "3", " 7 ", "0", "-1", "2.5", "abc", "1e1", "0x4", "9007199254740993"].map((raw) => {
    const value = Number(raw ?? undefined);
    return { raw, limit: Number.isSafeInteger(value) && value > 0 ? value : policy.DEFAULT_AUTO_LOOP_LIMIT };
  }),
  reserve: [[3, 2], [3, 3], [5, 4], [5, 6], [0, 0]].map(([limit, used]) => ({ limit, used, ok: policy.canReserve(limit, used, 0, 0) })),
  dates: ["2026-12-23T18:59:59.999Z", "2026-12-23T19:00:00.000Z", "2026-12-24T18:59:59Z", "2026-12-31T19:00:00Z"].map((at) => ({ at: Date.parse(at), date: policy.autoLoopBusinessDate(Date.parse(at)) })),
  revisions: [["題", "本文", null], ["題", "本文", "high"], ["a\"b", "行\n行\t\u2028", ""], ["", "", null]].map(([title, body, priority]) => ({ title, body, priority, revision: actioTaskRevision(title, body, priority) })),
};

// ---- 件数 ----
const row = (reference, phase, fields = {}) => ({ reference, phase, category: "Historic", project: "Cc", version: "v1", title: reference, detail: "", runId: null, questionId: null, attempt: 1, clarification: null, ...fields });
const countPool = [task("wait", { project: "Ai", category: "One,Two,One" }), task("work", { category: "One" }), task("reply"), task("implemented"), task("closed", { status: "done" }), task("closed-card", { status: "cancelled" }), task("complete", { category: "One" }),
  task("declined", { category: "One" }), task("assigned", { assigned: true, category: "One" }), task("off", { category: "Other" }), task("check", { title: "[確認] x", category: "One" }), task("ready", { category: "One" }), task("approved", { category: "Two" }), task("failed-done", { status: "done" })];
const tracked = [row("work", "pr_submitted"), row("reply", "preconfirm"), row("unclear", "unclear"), row("implemented", "implemented"), row("closed", "implemented"), row("closed-card", "preflight_needed"), row("failure", "failed"), row("failed-done", "failed"),
  row("complete", "completed"), row("declined", "declined"), row("ready", "preflight_ready"), row("approved", "preflight_confirmed"), row("stopping", "stopping"), row("timed", "timed_out", { project: "Ai", category: null }), row("reserved", "reserved"), row("delegated", "delegated")];
const plainCounts = (counts) => ({ total: counts.total, projects: Object.fromEntries(counts.projects), categories: Object.fromEntries(counts.categories) });
const counts = {
  tasks: countPool, tracked,
  cases: [[[], ["One"], false], [["Cc"], [], false], [[], [], false], [[], [], true]].map(([projects, categories, on]) => ({
    projects, categories, stampede: on,
    counts: plainCounts(statusPolicy.countAutoLoopStatus(statusPolicy.classifyAutoLoopTasks(countPool, tracked, new Set(projects), new Set(categories), on))),
  })),
};

// ---- 口 ----
const projects = [{ code: "Ai", project: "Amicii" }, { code: "Cc", project: "Concordia" }];
const findByCode = (code) => projects.find((item) => item.code === code) ?? null;
const listed = [task("actio:1", { category: "Label, Label" }), task("actio:2", { project: "Ai", category: "Other" }), task("actio:3", { priority: "high" })];
const routes = { projects, tasks: listed, categories: ["Label", "Other", "a,b"], calls: [] };
{
  const { db, raw } = await openTsDb(load);
  const repository = new AutoLoopRepository(db);
  const status = createAutoLoopStatus({ repository, projects: () => projects, listTasks: async () => listed, listCategories: async () => routes.categories, limit: async () => stampedePolicy.autoLoopLimit(await repository.stampede(), 3), now: () => now, warn: () => {} });
  const router = autoLoopRouter(repository, { findByCode }, status, async () => ({ running: false, reasons: [] }));
  const json = { "content-type": "application/json" };
  const call = async (method, path, body, headers = json) => {
    const answer = await callRoute(router, method, path, body, { headers });
    let parsed = JSON.parse(answer.body);
    if (method === "GET") delete parsed.effective;
    routes.calls.push({ method, path, body: body ?? null, raw: typeof body === "string", headers, status: answer.status, answer: parsed });
  };
  await call("PUT", "/categories/toggle", { label: "Label", enabled: true });	// 一覧をまだ読んでいない
  await call("GET", "/");
  await new Promise((resolve) => setImmediate(resolve));
  await call("GET", "/");
  for (const body of [undefined, "{oops", [], null, {}, { enabled: "true" }, { enabled: 1 }]) await call("PUT", "/Cc", body);
  await call("PUT", "/Cc", { enabled: true }, { "content-type": "text/plain" });
  await call("PUT", "/Cc", { enabled: true }, {});
  await call("PUT", "/Cc", { enabled: true }, { ...json, "sec-fetch-site": "cross-site" });
  await call("PUT", "/Cc", { enabled: true }, { "content-type": " Application/JSON; charset=utf-8", "sec-fetch-site": "same-origin" });
  await call("PUT", "/Nope", { enabled: true });
  await call("PUT", "/categories/toggle", { label: " Label ", enabled: true });
  for (const label of ["不明", "a,b", "", 3, undefined]) await call("PUT", "/categories/toggle", { label, enabled: true });
  await call("GET", "/");
  await call("PUT", "/mode/stampede", { enabled: true });
  await call("GET", "/");
  await call("PUT", "/mode/stampede", { enabled: false });
  await call("PUT", "/Cc", { enabled: false });
  await call("PUT", "/categories/toggle", { label: "Label", enabled: false });
  await call("GET", "/");
  routes.shapes = Object.fromEntries(["auto_loop_projects", "auto_loop_categories", "auto_loop_modes", "auto_loop_days", "auto_loop_tasks", "auto_loop_activity", "auto_loop_delivery"].map((name) => [name, tableColumns(raw, name)]));
}

// ---- 巡回: 渡した順と、人に聞いた作業 ----
const iso = (n) => `2026-12-${String(n).padStart(2, "0")}T00:00:00Z`;
const scenarios = [
  { name: "普段は優先度と古い順で 3 枠", projects: ["Cc"], categories: [], stampede: false, tasks: [
    task("actio:1", { priority: "medium", createdAt: iso(3) }), task("actio:2", { priority: "critical", createdAt: iso(9) }), task("actio:3", { priority: "high", createdAt: iso(1) }), task("actio:4", { project: "Ai", priority: "critical" }),
    task("actio:5", { status: "done", priority: "high" }), task("actio:6", { priority: "low" }), task("actio:7", { assigned: true, priority: "high" }), task("actio:8", { title: "[確認] 見る", priority: "high" }), task("actio:9", { priority: "low", createdAt: iso(2) })],
    steps: [{}, {}, { complete: ["actio:3"] }, { complete: ["actio:2", "actio:1"], fail: ["actio:6"] }, {}] },
  { name: "カテゴリは全部のつながったプロジェクトから", projects: ["Cc"], categories: ["Practice"], stampede: false, tasks: [
    task("actio:1"), task("actio:2", { project: "Ai", category: "other,　Practice ,Practice" }), task("actio:3", { category: "Practice" }), task("actio:4", { project: "Ai", category: "practice" }), task("actio:5", { project: "Xx", category: "Practice" })],
    steps: [{}, { complete: ["actio:1", "actio:2", "actio:3"] }] },
  { name: "突撃は新しい順で 5 枠", projects: [], categories: [], stampede: true, tasks: Array.from({ length: 9 }, (_, i) => task(`actio:${i + 1}`, { project: i % 2 ? "Ai" : "Cc", createdAt: iso(i + 1), priority: i === 0 ? "critical" : null })),
    steps: [{}, {}, { complete: ["actio:9", "actio:8"] }, { complete: ["actio:7"] }, {}] },
  { name: "突撃で人に聞く作業は 5 件まで待ち、ほかは回る", projects: [], categories: [], stampede: true, tasks: Array.from({ length: 14 }, (_, i) => task(`actio:${String(i + 1).padStart(2, "0")}`, { createdAt: iso(i + 1), needs: i >= 6 })),
    steps: [{}, {}, {}, { answer: { "actio:14": "承認", "actio:13": "見送り" } }, {}, { complete: ["actio:06", "actio:05"] }, { answer: { "actio:12": "承認" } }, {}] },
];
const ticks = [];
for (const scenario of scenarios) {
  const { db } = await openTsDb(load);
  const repository = new AutoLoopRepository(db);
  for (const code of scenario.projects) await repository.setEnabled(code, true);
  for (const label of scenario.categories) await repository.setCategoryEnabled(label, true);
  await repository.setStampede(scenario.stampede);
  const items = scenario.tasks.map((item) => ({ ...item, body: "requirements" }));
  const runs = new Map();
  const runOf = new Map();
  const answers = new Map();
  const questionOf = new Map();
  let questionId = 0;
  let invoked = [];
  const read = async (candidate) => items.find((item) => item.reference === candidate.reference);
  const appendNote = async (candidate, note) => {
    const item = await read(candidate);
    item.body += `\n\n${note}\n`;
    return actioTaskRevision(item.title, item.body, item.priority);
  };
  const warn = (context, error) => process.stderr.write(`${scenario.name}: ${context}: ${error}\n`);
  const createQuestion = async (item) => (questionOf.set(item.reference, ++questionId), questionId);
  const confirmation = new StampedeConfirmation({
    repository, read, createQuestion, appendNote, now: () => now, warn, inspect: async (item) => (item.needs ? "決めてください" : null),
    decision: async (loop) => (answers.has(loop.questionId) ? { text: answers.get(loop.questionId), at: now } : null),
  });
  const tick = new AutoLoopTick({
    repository, confirmation, cutoff: { reconcile: async () => undefined }, linkedProjects: async () => ["Cc", "Ai"], list: async (code) => items.filter((item) => item.project === code), read,
    inspect: async () => ({ kind: "ready", heavy: false, reason: "ok" }), createQuestion, answer: async () => null,
    invoke: async (item, runId) => (runs.set(runId, "delegated"), runOf.set(item.reference, runId), invoked.push(item.reference), { ok: true }),
    runOutcome: (id) => (runs.has(id) ? { phase: runs.get(id), detail: id } : null),
    capacity: async () => ({ limit: stampedePolicy.autoLoopLimit(await repository.stampede(), 3), globalLimit: 0, globalUsed: 0 }), now: () => now, warn,
  });
  const steps = [];
  for (const step of scenario.steps) {
    for (const reference of step.complete ?? []) if (runOf.has(reference)) runs.set(runOf.get(reference), "completed");
    for (const reference of step.fail ?? []) if (runOf.has(reference)) runs.set(runOf.get(reference), "failed");
    for (const [reference, text] of Object.entries(step.answer ?? {})) answers.set(questionOf.get(reference), text);
    invoked = [];
    now += 20_000;
    await tick.run(() => true);
    steps.push({ ...step, invoked, waiting: refs(await repository.tasks("preconfirm")).sort(), used: await repository.regressions.slotsUsed() });
  }
  ticks.push({ ...scenario, steps });
}

// ---- 日報の行と日付 ----
const report = { records: [["actio:b", "Cc", "二つめ", "declined", "見送り"], ["actio:a", "Cc", "一つめ\n改行", "implemented", "src/a.ts:1\nsrc/b.ts:2"], ["actio:c", "Ai", "三つめ", "unclear", "聞く"], ["actio:b", "Cc", "二つめ", "implemented", "根拠"]] };
{
  const { db } = await openTsDb(load);
  const repository = new AutoLoopRepository(db);
  now = start;
  for (const [reference, project, title, phase, detail] of report.records) await repository.record(task(reference, { project, title }), "v1", phase, detail, now);
  await repository.registerDay(now);
  now += 24 * 60 * 60 * 1000;
  await repository.registerDay(now);
  const today = policy.autoLoopBusinessDate(now);
  report.first = start;
  report.second = now;
  report.dates = await repository.reportDates(today);
  report.lines = await repository.report(report.dates[0]);
  report.reserved = [await repository.reserveDelivery("day:x", "c1", now), await repository.reserveDelivery("day:x", "c1", now)];
  report.retried = [await repository.retryDelivery("day:x", now - 1, now + 5), await repository.retryDelivery("day:x", now, now + 5)];
  await repository.reserveDelivery(`day:${report.dates[0]}`, "c1", now);
  await repository.delivered(`day:${report.dates[0]}`, "m1");
  report.after = await repository.reportDates(today);
}

// ---- /auto-loop ----
const command = [];
{
  const { db } = await openTsDb(load);
  const repository = new AutoLoopRepository(db);
  const run = async (options, { user = "owner", categories = ["運用"] } = {}) => {
    const said = [];
    await autoLoopCommand.execute({
      user: { id: user }, reply: async (body) => said.push(body.content), deferReply: async () => {}, editReply: async (body) => said.push(typeof body === "string" ? body : body.content),
      options: { getString: (name) => options[name] ?? null, getBoolean: (name) => options[name] },
    }, { subsidiaryId: null, autoLoop: { repository, projects: { findByCode }, canManage: (id) => id === "owner", listCategories: async () => { if (!categories) throw new Error("down"); return categories; } } });
    command.push({ options, user, categories, said, enabled: [...(await repository.enabled())], labels: [...(await repository.enabledCategories())], stampede: await repository.stampede() });
  };
  // 入にしたときの「動きません」の一文は C++ 版で理由が変わるので、頭の一行だけを照らす
  await run({ enabled: true, project: "Cc" }, { user: "guest" });
  await run({ enabled: true });
  await run({ enabled: true, project: "Cc", category: "運用" });
  await run({ enabled: true, project: "Cc" });
  await run({ enabled: true, project: "Zz" });
  await run({ enabled: false, project: "Cc" });
  await run({ enabled: true, category: "a,b" });
  await run({ enabled: true, category: "不明" });
  await run({ enabled: true, category: " 運用 " });
  await run({ enabled: false, category: "運用" }, { categories: null });
  await run({ enabled: true, category: "運用" }, { categories: null });
  await run({ enabled: true, mode: "rush" });
  await run({ enabled: true, mode: "stampede" });
  await run({ enabled: false, mode: "stampede" });
}

process.stdout.write(`${JSON.stringify({ order, counts, routes, ticks, report, command }, null, 1)}\n`);
