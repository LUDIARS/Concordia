// P9 の 5 段め、バグバウンティの期待値を TS 版で書き出す (計画の決定 64)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/bounty.mjs > native/parity/fixtures/bounty.json
// 動かすのは TS 版そのもの: src/api/bounty*.ts の口・src/bounty の受付と流れ・src/discord/bounty-*.ts の答え・src/deploy/service-deployed.ts の節。
// 走行 (委託)・Actio・投稿は偽物で、決めた答えを返して言った文だけを残す。C++ 版は走行の PR を結果の URL から読むので、番号は同じ物を渡す。
process.env.TZ = "Asia/Tokyo";
import crypto from "node:crypto";
import { register, syncBuiltinESMExports } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);

let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
let sequence = 0;
// 修正の依頼の区切りは TS 版ではタスクを作るときにも引く。C++ 版は hotfix のときだけなので、番号を進めない
crypto.randomUUID = () => {
  if (new Error().stack.includes("ensureTask")) return "00000000-0000-4000-8000-000000000000";
  return `00000000-0000-4000-8000-${String(++sequence).padStart(12, "0")}`;
};
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const load = (path) => import(new URL(path, new URL("../../../src/", import.meta.url)).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { BountyReportsRepo } = await load("db/bounty-reports-repo.ts");
const { BountyReportersRepo } = await load("db/bounty-reporters-repo.ts");
const { BountyEventsRepo } = await load("db/bounty-events-repo.ts");
const { BountyIntakeService } = await load("bounty/intake-service.ts");
const { BountyEventService } = await load("bounty/event-service.ts");
const { createBountyFlow } = await load("bounty/composition.ts");
const { verifyBountyOperator } = await load("bounty/operator-auth.ts");
const { bountyRouter } = await load("api/bounty.ts");
const { bountyActionsRouter } = await load("api/bounty-actions.ts");
const { bountyAdminReadRouter, bountyAdminActionsRouter } = await load("api/bounty-admin.ts");
const { bountyEventsReadRouter, bountyEventsAdminRouter } = await load("api/bounty-events.ts");
const { bountyPublicRouter, publicIssuesProjectsRouter } = await load("api/bounty-public.ts");
const { createBountyFlowDeps } = await load("discord/bounty-wiring.ts");
const flowUi = await load("discord/bounty-flow.ts");
const followUi = await load("discord/bounty-followup.ts");
const { buildBountyModal } = await load("discord/bounty-modal.ts");
const { composeResolvedBountySection } = await load("deploy/service-deployed.ts");

const { db } = await openTsDb(load);
const reports = new BountyReportsRepo(db), reporters = new BountyReportersRepo(db);
const PROJECTS = [
  { code: "Cf", project: "ConfluX", workflow: "revisor", open: true }, { code: "Cc", project: "Concordia", workflow: null, open: true },
  { code: "Ab", project: "abba", workflow: "revisor", open: false }, { code: "AB", project: "ABBA2", workflow: null, open: false },
];
const COMPANIES = { sub_1: ["concordia", " CF "] };
const SESSIONS = {
  s_hq: { id: "s_hq", active: true, companyId: null, requesterDiscordUserId: "400000000000000001" },
  s_sub: { id: "s_sub", active: true, companyId: "sub_1", requesterDiscordUserId: null },
  s_old: { id: "s_old", active: false, companyId: null, requesterDiscordUserId: null },
};
const world = { runs: {}, launchError: null, deliver: true, task: { ok: true }, taskStatus: null, taskPr: null, cocoiru: "cocoiru-key-0123456789", limit: 5 };
let said = [];
const events = new BountyEventService({ events: new BountyEventsRepo(db), projectCodes: () => PROJECTS.map((row) => row.code) });
const intake = new BountyIntakeService({
  reports, reporters, projects: () => PROJECTS, companyProjects: async (id) => COMPANIES[id] ?? null, session: (id) => SESSIONS[id] ?? null, events,
});
const project = (code) => PROJECTS.find((row) => row.code === code);
let taskNumber = 0;
let asked = null; // 直前に照会された走行
const flow = createBountyFlow({
  ledger: reports, reporters, sessionActive: (id) => SESSIONS[id]?.active === true, hotfixDailyLimit: () => world.limit,
  projects: {
    registered: () => PROJECTS.map((row) => row.code), companyProjects: async (id) => (id === null ? null : COMPANIES[id] ?? []),
    repoPath: (code) => (project(code) ? `/repo/${code}` : null), revisorWorkflow: (code) => project(code)?.workflow ?? null,
  },
  delegation: {
    launch: async (input) => {
      said.push(["launch", input.runId, input.project]);
      if (world.launchError) return { ok: false, error: world.launchError };
      world.runs[input.runId] = { status: "running", childSessionId: "runner-1", pr: null };
      return { ok: true };
    },
    findRun: async (id) => (asked = world.runs[id] ?? null),
  },
  actio: {
    createIssueTask: async (input) => {
      said.push(["task", input.reportId, input.project, input.title, input.description]);
      return world.task.ok ? { ok: true, taskRef: `actio:t${++taskNumber}` } : world.task;
    },
    taskStatus: async () => world.taskStatus,
  },
  prs: { prOfSession: async (id) => (id === "worker" ? world.taskPr : asked?.pr ?? null), sessionsOfTask: async () => (world.taskPr ? ["worker"] : []) },
  notifier: {
    replyToReporter: async (report, message) => { said.push(["reply", report.id, message]); return world.deliver; },
    notifyAuthority: async (message) => { said.push(["authority", message]); return true; },
  },
});
const verifyOperator = (platform, provided) => verifyBountyOperator({ platform, provided, botToken: "bot-token", cocoiruKey: world.cocoiru });
const publicDeps = { reports, reporters, projectPublic: (code) => (project(code) ? project(code).open : null), publicProjects: () => PROJECTS.filter((row) => row.open) };
const adminDeps = { reports, reporters, judgement: flow.judgement, fix: flow.fix, close: flow.close, hotfixDailyLimit: () => world.limit,
  cocoiruKey: { isSet: () => world.cocoiru !== null, set: async (key) => { world.cocoiru = key; } } };
const actions = bountyActionsRouter({ triage: flow.triage, judgement: flow.judgement, close: flow.close, verifyOperator, isAuthority: (_, id) => id === "500000000000000000" });
const routers = [
  ["/v1/bounty", bountyRouter({ intake, verifyOperator })], ["/v1/bounty", actions], ["/v1/bounty", bountyAdminReadRouter(adminDeps)], ["/v1/bounty", bountyPublicRouter(publicDeps)],
  ["/v1/bounty", bountyEventsReadRouter({ events })], ["/v1/projects", publicIssuesProjectsRouter(publicDeps)], ["/v1/admin/bounty", bountyAdminActionsRouter(adminDeps)],
  ["/v1/admin/bounty", bountyEventsAdminRouter({ events })],
];
const dispatch = async (method, target, body, headers) => {
  for (const [prefix, router] of routers) {
    if (!target.startsWith(`${prefix}/`)) continue;
    const answer = await callRoute(router, method, target.slice(prefix.length), body, { headers });
    if (answer.body !== JSON.stringify({ error: "not_found" })) return { status: answer.status, answer: JSON.parse(answer.body) };
  }
  throw new Error(`no route ${method} ${target}`);
};

const steps = [];
const add = (step) => {
  steps.push({ at: now, ...step, said });
  said = [];
  now += 1000;
};
const http = async (method, target, body, key) => {
  const { status, answer } = await dispatch(method, target, body, key ? { "x-concordia-bounty-operator": key } : {});
  add({ http: method, target, body: body ?? null, key: key ?? null, status, answer });
  return answer;
};
const set = (patch) => { Object.assign(world, patch); steps.push({ set: patch }); };
const run = (status, pr = null) => { // 今動いている走行をすべて終わらせる
  for (const one of Object.values(world.runs)) if (one.status === "running") Object.assign(one, { status, pr });
  steps.push({ run: status, pr });
};
const tick = async () => { await flow.tick(); add({ tick: true }); };
const accept = async (reportId, raw) => {
  const result = await flow.triage.acceptResult({ sessionId: "runner-1", reportId, raw });
  add({ accept: reportId, raw, answer: result });
};
const deployed = async (projectCode, code, hash, prs) => {
  const rows = await flow.resolveDeployment({ project: projectCode, code, hash, pullRequests: prs });
  add({ deployed: projectCode, code, hash, prs, answer: composeResolvedBountySection(rows) });
};
const later = (ms) => { now += ms; };
const dump = async () => {
  const table = (name) => db.query(`SELECT * FROM ${name} ORDER BY id`);
  add({ dump: true, answer: { reports: await table("bounty_reports"), history: await table("bounty_report_events"), reporters: await table("bounty_reporters"), events: await table("bounty_events") } });
};

// Discord の答え
const ui = createBountyFlowDeps({
  runtimeSubsidiaryId: null, operatorToken: () => "bot-token", registeredProjects: () => PROJECTS, companyProjects: () => null, log: { info() {}, warn() {} },
  callConcordia: async (method, path, body, headers) => (await dispatch(method, path, body, headers)).answer,
  publicNameOf: async (id) => (await reporters.findByKey({ subsidiary_id: null, platform: "discord", platform_user_id: id }))?.public_name ?? null,
});
let interactionId = 70000;
const interaction = (user, extra) => {
  const out = { id: `7000000000000${++interactionId}`, user: { id: user }, guildId: "100000000000000000", channelId: "200000000000000000", answers: [], ...extra };
  out.reply = async (value) => { out.answers.push(value.content); };
  out.deferReply = async () => {};
  out.editReply = async (value) => { out.answers.push(value.content); };
  out.showModal = async (modal) => { out.answers.push(modal.toJSON()); };
  out.channel = { send: async (value) => { said.push(["announce", "200000000000000000", value.content]); } };
  return out;
};
const bug = async (user, sub, values = {}) => {
  const call = interaction(user, { options: { getString: (name) => values[name] ?? null } });
  if (sub === "report") await call.showModal(buildBountyModal({ project: values.project ?? null, publicName: await ui.currentPublicName(user) }));
  else if (sub === "name") await flowUi.handleBountyName(call, ui);
  else if (sub === "withdraw") await flowUi.handleBountyWithdraw(call, ui);
  else if (sub === "amend") await followUi.handleBountyAmendOpen(call);
  else if (sub === "appeal") await followUi.handleBountyAppeal(call, ui);
  else await followUi.handleBountyClose(call, ui);
  add({ bug: sub, user, values, answer: call.answers[0] });
};
const modal = async (user, customId, fields, id) => {
  const call = interaction(user, { customId, fields: { getTextInputValue: (name) => { if (!(name in fields)) throw new Error("no field"); return fields[name]; } } });
  if (id) call.id = id;
  if (customId.startsWith(followUi.BOUNTY_AMEND_MODAL_PREFIX)) await followUi.handleBountyAmendSubmit(call, ui);
  else await flowUi.handleBountyModalSubmit(call, ui);
  add({ modal: customId, id: call.id, user, fields, answer: call.answers[0] });
  return call;
};

const R = "/v1/bounty/reports", A = "/v1/admin/bounty", KEY = "cocoiru-key-0123456789";
const latest = async () => (await db.query("SELECT id FROM bounty_reports ORDER BY rowid DESC LIMIT 1"))[0].id;

// 入力の検査と名乗り
for (const body of [undefined, [], {}, { session_id: "" }, { session_id: "s_hq", extra: 1 }, { session_id: "s_hq", actor: { user_id: "1" } }, { session_id: "s_hq", platform: "discord" }, { platform: "session", actor: { user_id: "1" } },
  { platform: "discord", actor: { user_id: "abc" } }, { platform: "discord", actor: { user_id: "400000000000000001" } }, { platform: "cocoiru", actor: { user_id: "u1" } }, { platform: "cocoiru" }, { session_id: "none" }, { session_id: "s_old" },
  { session_id: "s_hq", what_happened: "x".repeat(4001) }, { session_id: "s_hq", reply_to: { channel_id: "abc" } }, { session_id: "s_hq", project: "Zz" }, { session_id: "s_hq", project: "aB" }, { session_id: "s_sub", project: "Ab" }]) {
  await http("POST", R, body);
}
const person = (over = {}) => ({ platform: "cocoiru", actor: { user_id: "u1" }, client_key: "k1", project: "cf", what_happened: " 落ちる ", repro_steps: "開く", ...over });
for (const [body, key] of [[person(), "wrong"], [person({ client_key: undefined }), KEY], [person({ actor: { user_id: "u1", subsidiary_id: "nope" } }), KEY], [person({ public_name: "a@b" }), KEY],
  [person({ public_name: "https://x" }), KEY], [person({ public_name: "あ".repeat(33) }), KEY], [person({ event_id: "be_none" }), KEY], [person({ public_name: " たろう ", reply_to: { notify_ref: "n1" } }), KEY], [person({ what_happened: "違う" }), KEY],
  [person({ client_key: "k2", actor: { user_id: "u1", subsidiary_id: "sub_1" }, project: "CONCORDIA" }), KEY], [person({ client_key: "k2", actor: { user_id: "u1", subsidiary_id: "sub_1" }, project: "Cc", what_happened: undefined }), KEY],
  [person({ client_key: "k3", project: null }), KEY]]) await http("POST", R, body, key);
await http("POST", R, { session_id: " s_hq ", project: "Cf", what_happened: "同じ", repro_steps: "" });
await http("POST", R, { session_id: "s_hq", project: "Cf", what_happened: "同じ" });
await http("POST", R, { session_id: "s_hq", project: "Cf", what_happened: "同じ", client_key: "own" });
await http("POST", R, { session_id: "s_sub", project: "Cc", what_happened: "子会社" });
for (const [body, key] of [[{}, KEY], [{ platform: "discord", actor: { user_id: "abc" }, public_name: "x" }, KEY], [{ platform: "discord", actor: { user_id: "400000000000000001" }, public_name: "x" }, KEY],
  [{ platform: "cocoiru", actor: { user_id: "u9" }, public_name: "はなこ" }, KEY], [{ platform: "cocoiru", actor: { user_id: "u9" }, public_name: null }, KEY], [{ platform: "cocoiru", actor: { user_id: "u9" }, public_name: "<b>" }, KEY],
  [{ platform: "cocoiru", actor: { user_id: "u9", subsidiary_id: "x" }, public_name: "b" }, KEY]]) await http("POST", "/v1/bounty/reporters/public-name", body, key);
await dump();

// Discord の受付・追記・取り下げ
await bug("400000000000000001", "report", { project: " Cf " });
await bug("400000000000000001", "name", { name: "いち" });
await bug("400000000000000001", "name", { name: "a`b" });
await bug("400000000000000001", "report");
await modal("400000000000000001", "bounty:modal:report", { project: "Cf", what_happened: "保存できない", repro_steps: "押す", public_name: "" }, "710000000000000000");
const d1 = await latest();
await modal("400000000000000001", "bounty:modal:report", { project: "Cf", what_happened: "保存できない", public_name: "" }, "710000000000000000");
await modal("400000000000000002", "bounty:modal:report", { project: "Zz", what_happened: "消えた ```code```", repro_steps: "x".repeat(2500), public_name: "" });
await modal("400000000000000002", "bounty:modal:report", { project: "", what_happened: "何か", public_name: "に" });
const d2 = await latest();
await modal("400000000000000002", "bounty:modal:other", {});
await bug("400000000000000002", "withdraw", { id: "zzz" });
await bug("400000000000000001", "withdraw", { id: d2 });
await bug("400000000000000002", "withdraw", { id: d2 });
await bug("400000000000000002", "withdraw", { id: d2 });
await bug("400000000000000002", "amend", { id: "br_x" });
await bug("400000000000000002", "amend", { id: d1 });
await modal("400000000000000002", `bounty:modal:amend:${d1}`, { what_happened: "x", repro_steps: "" });
await modal("400000000000000001", `bounty:modal:amend:${d1}`, { what_happened: "x", repro_steps: "" });
await bug("400000000000000001", "appeal", { id: d1, reason: "なぜ" });
await bug("400000000000000001", "close", { id: d1, evidence: "見た" });
await bug("500000000000000000", "close", { id: d1, evidence: "見た" });
await bug("500000000000000000", "close", { id: "br_12345678", evidence: "見た" });
await http("GET", R);
for (const query of ["?status=x", "?status=received&limit=2&offset=1", "?company=hq", "?company=sub_1", "?project=Cf&limit=0", "?limit=-3", "?limit=999&offset=-1", "?event=none", "?event=be_x", "?limit=abc"]) await http("GET", R + query);

// 仕分け
await tick();
await tick();
const result = (over = {}) => ({ verdict: "accepted", severity: "s2", sensitive: false, self_inflicted: false, hotfix_eligible: true, public_title: " 保存に失敗する ", public_summary: "保存で落ちます", reason: "コードで確認", ...over });
const rows = await db.query("SELECT id, project_code, intake_key FROM bounty_reports ORDER BY rowid");
const [r1] = rows.map((row) => row.id);
await http("GET", `${R}/${r1}`);
await http("GET", `${R}/none`);
for (const raw of [null, {}, result({ verdict: "x", severity: "s9", sensitive: "no", public_title: 5, reason: "" }), result({ severity: null, public_title: null })]) await accept(d1, raw);
await tick();
await accept(r1, result({ duplicate_of: d1 }));
await accept(r1, result({ verdict: "duplicate", duplicate_of: r1 }));
await accept(r1, result({ reason: "x".repeat(1001) }));
await http("POST", `${A}/reports/${r1}/judgement`, { reason: "" });
await http("POST", `${A}/reports/${r1}/judgement`, { verdict: "nope", reason: "x" });
await http("POST", `${A}/reports/${r1}/judgement`, { reason: "x" });
await http("POST", `${A}/reports/none/judgement`, { reason: "x", severity: "s1" });
await http("POST", `${A}/reports/${r1}/judgement`, { reason: "深刻", severity: "s1", self_inflicted: true });
await http("POST", `${A}/reports/${r1}/judgement`, { reason: "重複", verdict: "duplicate", duplicate_of: r1 });
await http("POST", `${A}/reports/${r1}/judgement`, { reason: "重複", verdict: "duplicate" });
await http("POST", `${A}/reports/${d1}/judgement`, { reason: " 採用します ", verdict: "accepted", severity: "s3" });
await http("GET", `${R}/${d1}`);
await dump();
// 走行の結果が来ないまま終わる・消える・積めない
run("failed");
await tick();
run("completed");
world.runs = {}; steps.push({ forget_runs: true });
await tick();
later(11 * 60000);
await tick();
set({ launchError: "no runner" });
later(11 * 60000);
run("failed");
await tick();
await tick();
await tick();
await dump();
set({ launchError: null });

// 情報不足 → 追記 → もう一度仕分け → 重複 → 再審
await http("POST", R, person({ client_key: "k9", what_happened: "変" }), KEY);
const p9 = await latest();
await tick();
await accept(p9, result({ verdict: "needs_info", severity: null, public_title: null, reason: "手順が @here <@1> https://x 無い" }));
await http("POST", `${R}/${p9}/amend`, { platform: "cocoiru", actor: { user_id: "u1" } }, KEY);
await http("POST", `${R}/${p9}/amend`, { platform: "cocoiru", actor: { user_id: "u9" }, what_happened: "x" }, KEY);
await http("POST", `${R}/${p9}/amend`, { platform: "cocoiru", actor: { user_id: "u1" }, what_happened: "x".repeat(3999) }, KEY);
await http("POST", `${R}/${p9}/amend`, { platform: "cocoiru", actor: { user_id: "u1" }, repro_steps: "追加の手順" }, KEY);
await http("POST", `${R}/none/amend`, { platform: "cocoiru", actor: { user_id: "u1" }, repro_steps: "x" }, KEY);
await tick();
await accept(p9, result({ verdict: "duplicate", duplicate_of: ` ${d1} ` }));
await http("POST", `${R}/${p9}/withdraw`, { platform: "cocoiru", actor: { user_id: "u1" } }, KEY);
await http("POST", `${R}/${p9}/withdraw`, { platform: "cocoiru" }, KEY);
for (const [body, key] of [[{}, KEY], [{ platform: "cocoiru", actor: { user_id: "u9" }, reason: "x" }, KEY], [{ platform: "cocoiru", actor: { user_id: "u1" }, reason: " " }, KEY], [{ platform: "cocoiru", actor: { user_id: "u1" }, reason: "別の話" }, "bad"],
  [{ platform: "cocoiru", actor: { user_id: "u1" }, reason: "別の話" }, KEY], [{ platform: "cocoiru", actor: { user_id: "u1" }, reason: "もう一度" }, KEY], [{ session_id: "s_old", reason: "x" }, null]]) await http("POST", `${R}/${p9}/appeal`, body, key);
await http("GET", `${R}?status=duplicate`);
for (const body of [{}, { uphold: true, reason: "" }, { uphold: true, verdict: "duplicate", duplicate_of: "none", reason: "x" }, { uphold: false, reason: "変えない" }, { uphold: false, reason: "変えない" }]) await http("POST", `${A}/reports/${p9}/appeal-decision`, body);
await http("POST", `${A}/reports/none/appeal-decision`, { uphold: false, reason: "x" });
// 人が決めて採用 → Actio の失敗 → 作り直し → hotfix
set({ task: { ok: false, error: "actio_unavailable", detail: "timed  out\n now" } });
await http("POST", `${A}/reports/${p9}/judgement`, { verdict: "accepted", reason: "採用" });
await tick();
later(10 * 60000);
await tick();
await http("GET", `${R}?status=accepted`);
set({ task: { ok: false, error: "no_binding", detail: "none" } });
await http("POST", `${A}/reports/${p9}/retry-task`);
later(20 * 60000);
await tick();
set({ task: { ok: true }, limit: 0 });
await http("POST", `${A}/reports/${p9}/retry-task`);
await http("POST", `${A}/reports/${p9}/retry-task`);
await http("POST", `${A}/reports/none/retry-task`);
await http("POST", `${A}/reports/${r1}/retry-task`);
set({ limit: 2 });
// 採用の仕分けからそのまま hotfix へ
const fresh = async (key, code = "Cf", over = {}, patch = null) => {
  await http("POST", R, person({ client_key: key, project: code, what_happened: `${key} が動かない` }), KEY);
  const id = await latest();
  await tick();
  if (patch) set(patch);
  await accept(id, result(over));
  return id;
};
const h1 = await fresh("h1");
await http("GET", `${R}/${h1}`);
run("completed", "12");
await tick();
const h2 = await fresh("h2");
run("completed");
await tick();
await tick();
const h3 = await fresh("h3"); // 1 日の上限
const h4 = await fresh("h4", "Cc"); // Revisor の仕組みでない
later(24 * 3600000);
const h5 = await fresh("h5", "Cf", {}, { launchError: "busy", limit: 5 });
set({ launchError: null });
const h6 = await fresh("h6");
run("failed");
await tick();
const h7 = await fresh("h7", "Cf", { sensitive: undefined, public_summary: null, hotfix_eligible: null });
world.runs = {}; steps.push({ forget_runs: true });
const h8 = await fresh("h8");
world.runs = {}; steps.push({ forget_runs: true });
await tick();
later(10 * 60000);
await tick();
set({ taskPr: "21" });
await tick();
set({ taskPr: null });
await dump();
// 公開と反映
for (const query of ["", "?project=1x", "?project=Zz", "?project=Ab", "?project=Cf", "?project=Cc"]) await http("GET", `/v1/bounty/public-reports${query}`);
await http("GET", "/v1/projects/public-issues");
await deployed("Cf", "conflux", "abcdef1234567890", [1, 2]);
await deployed("Cc", "concordia", "abcdef1234567890", [21]);
await deployed("Cf", "conflux", "abcdef1234567890", [12, 21]);
await deployed("Cf", "conflux", "abcdef1234567890", [12, 21]);
await http("GET", "/v1/bounty/public-reports?project=Cf");
const h9 = await fresh("h9", "Cf", { hotfix_eligible: false });
const h10 = await fresh("h10", "Cf", { hotfix_eligible: false, sensitive: true });
set({ taskStatus: "done" });
await tick();
await tick();
for (const body of [{}, { evidence: " " }, { evidence: " 見て確かめた " }, { evidence: "二度" }]) await http("POST", `${A}/reports/${h9}/close`, body);
await http("POST", `${A}/reports/none/close`, { evidence: "x" });
set({ deliver: false });
await http("POST", `${A}/reports/${h10}/close`, { evidence: "見た" });
await http("POST", `${A}/reports/${h9}/judgement`, { verdict: "rejected", reason: "x" });
await http("POST", `${A}/reports/${h9}/judgement`, { severity: null, reason: "x" });
// Discord の報告者への返しと再審・閉じる
await modal("400000000000000003", "bounty:modal:report", { project: "Cf", what_happened: "色が違う", public_name: "さん" });
const d3 = await latest();
await tick();
await accept(d3, result({ verdict: "rejected", severity: null, reason: "仕様です" }));
await bug("400000000000000002", "appeal", { id: d3, reason: "違う" });
await bug("400000000000000003", "appeal", { id: d3, reason: " 違う " });
await bug("400000000000000003", "appeal", { id: d3, reason: "違う" });
await http("GET", `${R}?event=none&status=rejected`);
await http("POST", `${A}/reports/${d3}/appeal-decision`, { uphold: true, verdict: "accepted", reason: "見直し" });
await modal("400000000000000003", `bounty:modal:amend:${d3}`, { what_happened: "x", repro_steps: "" });
await bug("500000000000000000", "close", { id: d3, evidence: "見た" });
await bug("500000000000000000", "close", { id: d3, evidence: "見た" });
await dump();

// 企画
const E = `${A}/events`, DAY = 86400000;
const plan = (over = {}) => ({ title: " 冬の大掃除 ", starts_at: now - DAY, ends_at: now + DAY, projects: ["Cf", " Cc ", "Cf"], channels: ["cocoiru", "session"], guidance: " 気軽に ", ...over });
await http("GET", "/v1/bounty/events");
for (const body of [undefined, {}, plan({ x: 1 }), plan({ title: " " }), plan({ title: "a\nb" }), plan({ title: "x".repeat(101) }), plan({ title: "x".repeat(201) }), plan({ guidance: "x".repeat(1001) }), plan({ guidance: "a`b" }), plan({ starts_at: 0 }),
  plan({ starts_at: 1.5 }), plan({ ends_at: now - DAY }), plan({ projects: [] }), plan({ projects: [" "] }), plan({ projects: ["Zz"] }), plan({ channels: [] }), plan({ channels: ["x"] })]) await http("POST", E, body);
const e1 = (await http("POST", E, plan())).event.id;
const e2 = (await http("POST", E, plan({ title: "早い", ends_at: now + DAY / 2, projects: ["Cf"], guidance: undefined }))).event.id;
const e3 = (await http("POST", E, plan({ title: "あと", starts_at: now + DAY, ends_at: now + 2 * DAY }))).event.id;
await http("POST", R, person({ client_key: "e1", what_happened: "企画" }), KEY);
await http("POST", R, person({ client_key: "e2", what_happened: "企画", event_id: e1 }), KEY);
await http("POST", R, person({ client_key: "e3", what_happened: "", event_id: e3 }), KEY);
await http("POST", R, person({ client_key: "e4", what_happened: "", project: "Cc" }), KEY);
await http("POST", R, person({ client_key: "e5", project: null, event_id: e1 }), KEY);
await http("GET", `${R}?event=${e1}`);
for (const [id, body] of [["none", {}], [e1, { x: 1 }], [e1, {}], [e1, { title: "改" }], [e1, { starts_at: 5 }], [e1, { projects: ["Cf"] }], [e1, { projects: ["Cc", "Ab", "Cf"], channels: ["discord"] }], [e3, { projects: ["Ab"], starts_at: now + 1000 }], [e3, { ends_at: 5 }]]) {
  await http("PATCH", `${E}/${id}`, body);
}
await http("POST", `${E}/none/end`);
await http("POST", `${E}/${e2}/end`);
await http("POST", `${E}/${e2}/end`);
await http("PATCH", `${E}/${e2}`, { title: "x" });
await http("GET", "/v1/bounty/events");
await http("GET", `${R}/${await latest()}`);
await dump();
// 鍵
await http("GET", `${A}/cocoiru-key`);
for (const body of [{}, { key: "short" }, { key: " " }, { key: "another-key-0123456789" }]) await http("PUT", `${A}/cocoiru-key`, body);

process.stdout.write(`${JSON.stringify({ projects: PROJECTS, companies: COMPANIES, sessions: SESSIONS, world: { limit: 5, cocoiru: KEY }, steps }, null, 1)}\n`);
