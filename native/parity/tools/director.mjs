// P9 の 16 段め、Director (案件と工程の記録・状態の判定) の期待値を TS 版で書き出す (計画の決定 71)。
//   ZOD_DIR=<zod の場所> YAML_DIR=<js-yaml の場所> node --experimental-transform-types --no-warnings native/parity/tools/director.mjs > native/parity/fixtures/director.json
// 動かすのは TS 版そのもの: src/api/director.ts の口・src/director/{service,repo,patrol,inquiry-patrol,step-card}.ts。DB は node:sqlite の上に TS 版の移行を当てた物。
// Genius は「届かない」組み立てで動かす (C++ 版は前例を引かない)。uuid と時刻は決まった並びにする。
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

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { DirectorRepo } = await load("director/repo.ts");
const { DirectorService } = await load("director/service.ts");
const { directorRouter } = await load("api/director.ts");
const { eventBus } = await load("events.ts");
const { planTeamPatrol, nextExecutableStep } = await load("director/patrol.ts");
const { judgeStall } = await load("director/inquiry-patrol.ts");
const { renderCaseStatusCard } = await load("director/step-card.ts");

const { db, raw } = await openTsDb(load);
const repo = new DirectorRepo(db);
const service = new DirectorService({ repo, genius: { query: async () => { throw new Error("unavailable"); } }, scoreMin: 0.5, now: () => now });
//TS 版は now を裸で渡すので、口からの変化ではイベントが出ない (this が無く例外になり、握りつぶされる)。設計どおりに出る形にして、知らせる条件を照らす
service.now = service.now.bind(service);
const router = directorRouter({ service });
let changed = [];
eventBus.subscribe((event) => event.type === "director.step_changed" && changed.push(event.case_id));

const routes = [];
async function call(method, path, body, { sql, after = 1000 } = {}) {
  now += after;
  for (const [text, ...params] of sql ?? []) raw.prepare(text).run(...params);
  changed = [];
  const answer = await callRoute(router, method, path, body);
  routes.push({ method, path, body: body ?? null, raw: typeof body === "string", sql: sql ?? [], after, status: answer.status, answer: JSON.parse(answer.body), changed });
  return routes.at(-1).answer;
}
const step = (kind, title, extra = {}) => ({ kind, title, ...extra });

await call("GET", "/cases");
const main = await call("POST", "/cases", { title: " 目標の画面 ", goal: "作る", project: "concordia", team_id: "t1", session_id: null, extra: 1,
  steps: [step("plan", "設計"), step("implement", " 実装 ", { task_path: "spec/plan/x.md", delegation_run_id: "run-1", handoff_note: "読んでから" }), step("confirm", "確認", { local_pr_id: "9", confirm_run_id: null })] });
for (const body of [null, "{oops", {}, { title: "", goal: "g", project: "p", steps: [step("plan", "x")] }, { title: "t", goal: "g", project: "p", steps: [] }, { title: "t", goal: "g", project: "p", steps: [step("nope", "x")] },
  { title: "t", goal: "g", project: "p", steps: Array.from({ length: 51 }, () => step("plan", "x")) }, { title: "字".repeat(201), goal: "g", project: "p", steps: [step("plan", "x")] }, { title: "t", goal: "g", project: "p", team_id: "", steps: [step("plan", "x")] }]) await call("POST", "/cases", body);
const id = main.case.id;
const [plan, impl, confirm] = main.steps.map((row) => row.id);
const other = await call("POST", "/cases", { title: "別", goal: "g", project: "p", steps: [step("implement", "一人")] });
await call("GET", `/cases/${id}`);
await call("GET", "/cases/none");
await call("POST", `/cases/${id}/steps`, step("delegate", " 追加 ", { delegation_run_id: "無視", task_path: null }));
await call("POST", `/cases/${id}/steps`, step("delegate", ""));
await call("POST", "/cases/none/steps", step("delegate", "x"));
//遷移
for (const [target, body] of [[impl, { status: "active" }], [impl, { status: "pending" }], [impl, { status: "active" }], [impl, { handoff_note: " 途中 " }], [impl, { status: "blocked", handoff_note: "止" }], [impl, { handoff_note: "止まった訳" }], [impl, { status: "blocked" }], [impl, { handoff_note: null }],
  [impl, {}], [impl, { status: "done" }], [impl, { handoff_note: "" }], [impl, null], [impl, { status: "pending" }], ["none", { status: "active" }], [other.steps[0].id, { status: "active" }]]) await call("PATCH", `/cases/${id}/steps/${target}`, body);
//設計
const doc = "# 設計\n\n## 背景\nx\n\n##  受け入れ条件 \r\n- 画面が出る\r\n- 切り替わる\n### 小さい見出し\nz\n\n## 次\ny";
for (const body of [{ markdown: "# 無い" }, { markdown: "## 受け入れ条件\n\n## 次" }, { markdown: "" }, {}, { markdown: doc, md_ref: "plans/a.md" }, { markdown: doc }]) await call("POST", `/cases/${id}/plan`, body);
await call("POST", `/cases/${other.case.id}/plan`, { markdown: doc });
await call("POST", "/cases/none/plan", { markdown: doc });
for (const body of [{ action: "approve", version: 1 }, { action: "revise", version: 2 }, { action: "revise", version: 2, instruction: " " }, { action: "revise", version: 2, instruction: " 直す " }, { action: "approve", version: 2 }, { action: "x", version: 2 }, { action: "approve", version: 0 }, { action: "approve", version: 1.5 }]) await call("POST", `/cases/${id}/plan/action`, body);
await call("POST", `/cases/${id}/plan`, { markdown: doc, md_ref: null });
await call("POST", `/cases/${id}/plan/action`, { action: "approve", version: 3 });
await call("POST", `/cases/${id}/plan/action`, { action: "approve", version: 3 });
await call("POST", `/cases/${id}/plan`, { markdown: doc });
await call("POST", `/cases/${other.case.id}/plan/action`, { action: "approve", version: 1 });
const dropped = await call("POST", "/cases", { title: "捨てる", goal: "g", project: "p", team_id: "t1", steps: [step("plan", "案")] });
await call("POST", `/cases/${dropped.case.id}/plan`, { markdown: doc });
await call("POST", `/cases/${dropped.case.id}/plan/action`, { action: "discard", version: 1 });
//判断
const ask = (kind, extra = {}) => ({ kind, question: " どうする ", impact: "広い", ...extra });
for (const [target, body] of [[confirm, ask("design", { facts: ["a", "b"], options: ["甲", "乙"] })], [confirm, ask("priority")], [confirm, ask("scope", { options: ["甲"] })], [confirm, ask("authority")], [plan, ask("authority")], [confirm, ask("other")], [confirm, ask("scope", { options: Array.from({ length: 26 }, () => "x") })], [confirm, ask("scope", { facts: [""] })], ["none", ask("scope")]]) {
  await call("POST", `/cases/${id}/steps/${target}/decisions`, body);
}
await call("GET", `/cases/${id}`);
//一覧と気になる所
const many = await call("POST", "/cases", { title: "使い切り", goal: "g", project: "p", team_id: "t1", steps: Array.from({ length: 10 }, (_, i) => step("implement", `s${i}`, { delegation_run_id: `r${i}` })) });
await call("GET", "/cases");
await call("GET", "/cases?team_id=t1&limit=2");
await call("GET", "/cases?team_id=%20&limit=0");
await call("GET", "/cases?team_id=t9");
await call("GET", "/issue-signals?team_id=t1", undefined, { sql: [
  ["UPDATE director_steps SET status = 'blocked', handoff_note = 'delegation run r0 not found' WHERE id = ?", many.steps[0].id],
  ["UPDATE director_steps SET status = 'blocked', handoff_note = 'delegation run r1 failed' WHERE id = ?", many.steps[1].id],
  ["UPDATE director_steps SET status = 'blocked', handoff_note = 'delegation run r9 failed' WHERE id = ?", many.steps[2].id],
  ["UPDATE director_steps SET status = 'blocked', handoff_note = NULL WHERE id = ?", many.steps[3].id],
] });
await call("GET", "/cases?team_id=t1");
await call("GET", "/issue-signals?team_id=t1&days=2", undefined, { after: 3 * 86_400_000 });
for (const query of ["", "?team_id=", `?team_id=${"x".repeat(201)}`, "?team_id=t1&days=x", "?team_id=t1&days=500", "?team_id=t1&days=-1"]) await call("GET", `/issue-signals${query}`);
raw.prepare("UPDATE director_decisions SET genius_available = 1, facts_json = ?, genius_cards_json = ? WHERE case_id = ? AND kind = 'priority'").run('["a",1,"b"]', '[{"id":"k","title":"前例","score":0.5,"tags":["x"],"category":null,"more":1}]', id);
routes.push({ method: "SQL", sql: [["UPDATE director_decisions SET genius_available = 1, facts_json = ?, genius_cards_json = ? WHERE case_id = ? AND kind = 'priority'", '["a",1,"b"]', '[{"id":"k","title":"前例","score":0.5,"tags":["x"],"category":null,"more":1}]', id]] });
await call("GET", `/cases/${id}`);

//見回りの判定
const row = (cid, extra = {}) => ({ id: cid, title: `案件 ${cid}`, goal: "g", project: "p", session_id: null, team_id: "t1", created_at: 1, updated_at: 1, ...extra });
const part = (cid, sequence, kind, status, extra = {}) => ({ id: `${cid}-${sequence}`, case_id: cid, sequence, kind, title: `工程 ${sequence}`, status, task_path: null, delegation_run_id: null, local_pr_id: null, confirm_run_id: null, handoff_note: null, created_at: 1, updated_at: 1, ...extra });
const runs = { ok: "completed", ng: "failed", sp: "spawn_failed", go: "running", wait: "queued", stop: "blocked", canceled: "cancelled" };
const scenes = {
  空: [],
  終わった: [{ case: row("a"), steps: [part("a", 1, "implement", "active", { delegation_run_id: "ok" }), part("a", 2, "delegate", "pending"), part("a", 3, "implement", "pending")] }],
  失敗: [{ case: row("a"), steps: [part("a", 1, "implement", "active", { delegation_run_id: "ng" }), part("a", 2, "implement", "pending")] }, { case: row("b"), steps: [part("b", 1, "delegate", "active", { delegation_run_id: "sp" })] }, { case: row("c"), steps: [part("c", 1, "delegate", "active", { delegation_run_id: "none" })] }, { case: row("d", { created_at: 0 }), steps: [part("d", 1, "implement", "pending")] }],
  動いている: [{ case: row("a"), steps: [part("a", 1, "implement", "active", { delegation_run_id: "go" })] }, { case: row("b"), steps: [part("b", 1, "implement", "pending")] }],
  人の工程: [{ case: row("a"), steps: [part("a", 1, "review", "active"), part("a", 2, "implement", "pending")] }, { case: row("b"), steps: [part("b", 1, "implement", "active")] }],
  止まり: [{ case: row("b"), steps: [part("b", 2, "implement", "pending"), part("b", 1, "plan", "blocked")] }, { case: row("a"), steps: [part("a", 1, "implement", "pending")] }, { case: row("B"), steps: [part("B", 1, "implement", "pending")] }],
  使い切り: [{ case: row("a"), steps: [...Array.from({ length: 10 }, (_, i) => part("a", i + 1, "implement", "completed", { delegation_run_id: "ok" })), part("a", 11, "implement", "pending")] }, { case: row("b"), steps: [part("b", 1, "implement", "cancelled"), part("b", 2, "delegate", "pending", { delegation_run_id: "go" })] }],
  ほかの状態: [{ case: row("a"), steps: [part("a", 1, "implement", "active", { delegation_run_id: "stop" })] }, { case: row("b"), steps: [part("b", 1, "implement", "active", { delegation_run_id: "canceled" })] }],
};
const patrol = Object.entries(scenes).map(([name, cases]) => ({ name, cases, actions: planTeamPatrol({ cases, findRun: (run) => (run in runs ? { id: run, status: runs[run], error: null } : null) }),
  next: cases.map((view) => nextExecutableStep(view.steps)?.id ?? null),
  stall: cases.map((view) => [0, 1, 2, 3, 9].map((stallTicks) => {
    const verdict = judgeStall({ hasOpenWork: view.steps.some((s) => s.status !== "completed" && s.status !== "cancelled"), hasExecutableStep: nextExecutableStep(view.steps) != null, hasActiveStep: view.steps.some((s) => s.status === "active"), stallTicks });
    return { stalled: verdict.type === "stalled", ticks: verdict.type === "reset" ? 0 : verdict.ticks };
  })) }));
const cardCases = [...Object.values(scenes).flat(), { case: row("z", { title: "  長い\n題 ".repeat(40) }), steps: [] },
  { case: row("y"), steps: [part("y", 1, "plan", "completed"), part("y", 2, "implement", "completed")] },
  { case: row("x"), steps: [part("x", 3, "confirm", "blocked", { title: "", handoff_note: " 理由\t が\n長い ".repeat(30) }), part("x", 1, "plan", "completed"), part("x", 2, "implement", "active", { title: "題".repeat(80) })] },
  { case: row("w"), steps: Array.from({ length: 50 }, (_, i) => part("w", i + 1, "implement", i === 40 ? "blocked" : "pending", { title: `長い工程の名前 ${i} `.repeat(6), handoff_note: "絵文字🧪と理由".repeat(20) })) }];
const cards = cardCases.map((view) => ({ ...view, content: renderCaseStatusCard(view).content }));
const out = { start, routes, runs, patrol, cards, columns: Object.fromEntries(["director_cases", "director_steps", "director_decisions"].map((table) => [table, tableColumns(raw, table)])) };
process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
