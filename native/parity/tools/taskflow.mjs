// P7c の突き合わせの期待値を TS 版で書き出す (計画の §3、決定 39)。
//   node --experimental-transform-types --no-warnings native/parity/tools/taskflow.mjs > native/parity/fixtures/taskflow.json
// パッケージは入れない。zod は zod-lite.mjs、hono は ts-loader.mjs の覚えるだけの代わり、DB は node:sqlite。
// 動かすのは TS 版そのもの: 棚卸しの分類・書き込み前の確かめ・Actio のタスク → 棚卸しの 1 件 (revision)・確認の書き込みの中身・
// 要約の文・1 日分の読み取り・表 (actio_triage_*・actio_checksheet_*) の読み書き・動き (読み取り → 承認 → cancelled、
// チェックシート → done) を偽の Actio (台本どおりに答える transport) で回し、送った要求と結果を書き出す。
// 口 (/v1/admin/taskflow-triage・/v1/admin/taskflow-confirmations・/v1/taskflow/overview) は偽の runtime / store で答えを書き出す。
// randomUUID の ID は書き出す前に出てきた順の "uuid-<n>" に置き換える (C++ 版の比べ方も同じ)。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const { classifyTriageTasks, cancellationAction } = await load("taskflow/triage-policy.ts");
const { triageTask } = await load("taskflow/triage-actio.ts");
const { summarizeTriage } = await load("taskflow/triage-report.ts");
const { scanTriage, triageBindingKey } = await load("taskflow/triage-scan.ts");
const { TriageRepository } = await load("taskflow/triage-repository.ts");
const { createTriageRuntime } = await load("taskflow/triage-runtime.ts");
const { confirmationPatch, confirmationReadback } = await load("taskflow/confirmation-policy.ts");
const { ActioWorkflowClient } = await load("taskflow/actio-task-client.ts");
const { actingForHeaders } = await load("taskflow/actio-acting-for.ts");
const { overviewPageFailure } = await load("taskflow/actio-overview-pages.ts");
const { confirmationChecksheetNotice } = await load("discord/actio-triage.ts");
const { taskflowTriageRouter } = await load("api/taskflow-triage.ts");
const { taskflowConfirmationsRouter } = await load("api/taskflow-confirmations.ts");
const { taskflowRouter } = await load("api/taskflow.ts");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));
const UUID = /[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}/g;
// 出てきた順に uuid-<n> へ (文字列の中のものも)
function normalizeIds(value, seen = new Map()) {
  if (typeof value === "string") {
    return value.replace(UUID, (id) => {
      if (!seen.has(id)) seen.set(id, `uuid-${seen.size + 1}`);
      return seen.get(id);
    });
  }
  if (Array.isArray(value)) return value.map((v) => normalizeIds(v, seen));
  if (value && typeof value === "object") {
    return Object.fromEntries(Object.entries(value).map(([k, v]) => [normalizeIds(k, seen), normalizeIds(v, seen)]));
  }
  return value;
}

// ---- localeCompare (C++ 版の近似が同じ順を出す範囲) ----
const pairs = [
  ["2026-12-01T00:00:00.000Z", "2026-12-01T00:00:00.000Z"], ["2026-12-01T00:00:00.000Z", "2026-12-02T00:00:00.000Z"],
  ["2026-12-01T09:00:00Z", "2026-12-01T09:00:00.5Z"], ["2026-12-01", "2026-12-01T00:00:00Z"],
  ["0a1b2c3d-0000-4000-8000-000000000001", "0a1b2c3d-0000-4000-8000-00000000000a"], ["task-10", "task-9"], ["task_1", "task-1"],
  ["a", "B"], ["A", "a"], ["b", "A"], ["abc", "ABC"], ["Concordia", "concordia"], ["Actio", "Concordia"], ["alpha beta", "alpha-beta"],
  ["ICE", "ice"], ["x1", "x01"], ["1", "a"], ["Z", "1"], ["", "a"], ["a", ""], ["a.b", "a-b"], ["a b", "ab"],
  ["さくら", "サクラ"], ["さくら", "すみれ"], ["カタカナ", "ひらがな"], ["漢字", "かな"], ["漢字", "感じ"], ["東京", "大阪"],
  ["実装", "確認"], ["[確認] x", "[確認] y"], ["(a)", "[a]"], ["#1", "1"], ["$", "0"], ["~", "_"], ["Ａ", "A"], ["１", "1"],
  ["プロジェクトA", "プロジェクトB"], ["タスク", "タスク 2"], ["abc", "abd"], ["日本", "English"], ["日本", "123"],
];
out.locale_compare = pairs.map(([a, b]) => ({ a, b, result: Math.sign(a.localeCompare(b)) }));

// ---- 分類 (TS 版 triage-policy.test.ts の場合 + 足した場合) ----
const now = Date.parse("2026-12-14T00:00:00.000Z");
const day = 24 * 60 * 60 * 1000;
const iso = (ms) => new Date(ms).toISOString();
const task = (over) => ({
  id: "t", title: "作業", body: "", revision: "r", team: null, source: "concordia.taskflow.v3", status: "open", working: false,
  createdAt: "2026-12-01T00:00:00.000Z", lastChanged: "2026-12-10T00:00:00.000Z", prs: [], ...over,
});
const classifyCases = [
  { name: "test", tasks: [
    task({ id: "u", title: "未達受け入れ条件: X" }),
    task({ id: "r", title: "[確認] concordia #1", prs: ["concordia #1"] }),
    task({ id: "s", lastChanged: iso(now - 15 * day) }),
    task({ id: "w", body: "本文" }),
    task({ id: "w2", body: "本文", team: "team-a" }),
    task({ id: "d", body: "本文", createdAt: "2026-12-02T00:00:00.000Z" }),
    task({ id: "x", body: "  " }),
  ] },
  { name: "unmet_forms", tasks: [
    task({ id: "a", title: "未達受け入れ条件：全角" }), task({ id: "b", title: "未達受け入れ条件 　: 空白" }),
    task({ id: "c", title: "未達受け入れ条件 X: 違う" }), task({ id: "d", title: "未達受け入れ条件: 別の発行元", source: "other" }),
    task({ id: "e", title: "未達受け入れ条件:", source: null }), task({ id: "f", title: " 未達受け入れ条件: 先頭の空白" }),
  ] },
  { name: "review_and_order", tasks: [
    task({ id: "b", title: "[確認]", createdAt: "2026-12-01T00:00:00.000Z" }),
    task({ id: "a", title: "[確認] x", prs: ["https://github.com/o/r/pull/1", "o/r #2"], createdAt: "2026-12-01T00:00:00.000Z" }),
    task({ id: "c", title: "確認", createdAt: "2026-11-30T23:59:59.999Z" }),
  ] },
  { name: "duplicates", tasks: [
    task({ id: "3", body: "同じ", createdAt: "2026-12-03T00:00:00.000Z" }), task({ id: "1", body: "同じ", createdAt: "2026-12-01T00:00:00.000Z" }),
    task({ id: "2", body: "同じ", createdAt: "2026-12-02T00:00:00.000Z" }), task({ id: "4", body: "同じ", source: "other" }),
    task({ id: "5", body: "同じ", title: "別" }), task({ id: "6", body: "同じ ", createdAt: "2026-12-04T00:00:00.000Z" }),
    task({ id: "7", body: "同じ", createdAt: "2026-12-05T00:00:00.000Z", lastChanged: iso(now - 30 * day) }),
  ] },
  { name: "stale_edges", tasks: [
    task({ id: "a", lastChanged: iso(now - 14 * day) }), task({ id: "b", lastChanged: iso(now - 14 * day - 1) }),
    task({ id: "c", lastChanged: "not a date" }), task({ id: "d", lastChanged: "2026-11-01" }),
    task({ id: "e", lastChanged: "2026-11-01T00:00:00+09:00" }), task({ id: "f", lastChanged: "2026-12-13T00:00:00.000Z" }),
  ] },
];
out.classify = classifyCases.map(({ name, tasks }) => ({
  name, now, tasks,
  result: classifyTriageTasks(tasks, now).map(({ task: t, category, reason, keep }) => ({ id: t.id, category, reason, keep: keep?.id ?? null })),
}));

// ---- 書き込み前の確かめ ----
const target = { id: "t", title: "T", revision: "r1" };
const keepTarget = { id: "k", title: "K", revision: "k1" };
const actual = (over) => task({ id: "t", revision: "r1", ...over });
out.cancellation = [
  [{ task: target, reason: "x" }, actual({}), null],
  [{ task: target, reason: "x" }, null, null],
  [{ task: target, reason: "x" }, actual({ revision: "r2" }), null],
  [{ task: target, reason: "x" }, actual({ status: "in_progress" }), null],
  [{ task: target, reason: "x" }, actual({ working: true }), null],
  [{ task: target, reason: "x" }, actual({ id: "other" }), null],
  [{ task: target, keep: keepTarget, reason: "x" }, actual({}), task({ id: "k", revision: "k1" })],
  [{ task: target, keep: keepTarget, reason: "x" }, actual({}), null],
  [{ task: target, keep: keepTarget, reason: "x" }, actual({}), task({ id: "k", revision: "k2" })],
  [{ task: target, keep: keepTarget, reason: "x" }, actual({}), task({ id: "k", revision: "k1", status: "done" })],
].map(([proposal, t, kept]) => ({ proposal, target: t, kept, result: cancellationAction(proposal, t, kept) }));

// ---- Actio のタスク → 棚卸しの 1 件 ----
const evidence = (over) => ({
  provider: "github", repository: "github.com/o/r", id: "pr-1", number: 1, url: "https://github.com/o/r/pull/1", head_sha: "a",
  reviewed_head_sha: "a", state: "open", review: "approved", reflection: "unknown", observed_at: "2026-12-01T00:00:00.000Z", ...over,
});
const actioTask = (over) => ({
  id: "task-1", title: "作業", description: "本文", projectId: "p1", ownerId: "owner", teamId: null, assigneeId: null, status: "open",
  source: "concordia.taskflow.v3", sourceRef: "ref", pluginId: "concordia.taskflow.v3",
  pluginPayload: { version: 3, kind: "実装", memory_links: [], issued_by_session_id: null, working_session_id: null },
  createdAt: "2026-12-01T00:00:00.000Z", updatedAt: "2026-12-02T00:00:00.000Z", priority: "high", ...over,
});
const triageInputs = [
  actioTask({}),
  actioTask({ description: null, updatedAt: undefined, priority: undefined, assigneeId: undefined, teamId: "team-a" }),
  actioTask({ description: undefined }),
  actioTask({ pluginPayload: null }),
  actioTask({ pluginPayload: { working_session_id: "session-1" } }),
  actioTask({ pluginPayload: { working_session_id: " " } }),
  actioTask({ pluginPayload: { working_session_id: 5 } }),
  actioTask({ title: "[確認] concordia #12", description: "見て https://github.com/o/r/pull/3 と https://github.com/o/r/pull/3 と https://github.com/a.b/c-d_e/pull/45x" }),
  actioTask({ title: "[確認] concordia #12" }),
  actioTask({ title: "[確認]　org/repo.js　#7 残り" }),
  actioTask({ title: "[確認] concordia#12" }),
  actioTask({ title: "[確認] concordia #12", pluginPayload: { pull_requests: [evidence({}), evidence({ id: "pr-2", number: 2, url: null })] } }),
  actioTask({ title: "[確認] concordia #12", pluginPayload: { pull_requests: [evidence({}), evidence({ number: 0 })] } }),
  actioTask({ title: "[確認] concordia #12", pluginPayload: { pull_requests: [evidence({ url: "not a url" })] } }),
  actioTask({ title: "[確認] concordia #12", pluginPayload: { pull_requests: [evidence({ observed_at: "2026-02-30T00:00:00Z" })] } }),
  actioTask({ title: "[確認] concordia #12", pluginPayload: { pull_requests: [evidence({ observed_at: "2026-12-01T00:00:00+09:00" })] } }),
  actioTask({ description: "https://github.com/o/r/pull/9", pluginPayload: { pull_requests: [evidence({ url: null, number: 9.5 })] } }),
  actioTask({ description: "x https://github.com/o/r/pull/1 y", pluginPayload: { pull_requests: [evidence({})] } }),
  actioTask({ pluginPayload: { pull_requests: "none", z: 1, a: [1, 2.5, "x"], n: null } }),
  actioTask({ pluginPayload: { pull_requests: null } }),
  actioTask({ pluginPayload: { pull_requests: [evidence({ provider: "gitlab" })] } }),
];
out.triage_task = triageInputs.map((input) => {
  try { return { task: plain(input), result: triageTask(input) }; } catch (e) { return { task: plain(input), error: errorOf(e) }; }
});

// ---- 確認の書き込みの中身と読み戻し ----
const decision = (over) => ({ id: "dec-1", action: "confirmed", note: "", actor: "local-admin", at: Date.parse("2026-12-14T01:02:03.004Z"), ...over });
const review = (over) => task({ id: "t", revision: "r1", title: "[確認] concordia #1", body: "本文", ...over });
out.confirmation = [
  [review({}), decision({})],
  [review({ body: "" }), decision({ action: "problem", note: "直してください" })],
  [review({}), decision({ action: "problem", note: "x" })],
  [review({ title: "確認" }), decision({})],
  [review({ revision: "r2" }), decision({})],
  [review({ status: "in_progress" }), decision({})],
  [review({ working: true }), decision({})],
  [null, decision({})],
].map(([t, d]) => {
  const patch = confirmationPatch(t, target, d);
  const readbacks = patch ? [
    { task: { ...t, status: patch.status, body: patch.description } }, { task: { ...t, status: "open", body: patch.description } },
    { task: { ...t, status: patch.status, body: "違う" } }, { task: null },
  ].map((r) => ({ ...r, result: confirmationReadback(r.task, patch) })) : [];
  return { task: t, target, decision: d, patch: patch ?? null, readbacks };
});

// ---- 要約 ----
const report = {
  date: "2026-12-14",
  projects: [
    { project: "Concordia", entries: [
      { id: "1", title: "未達受け入れ条件: X\r\n二行目", category: "unmet", reason: "過去の条件別の自動生成。本文を記録として残して閉じる候補。" },
      { id: "2", title: "[確認] concordia #1", category: "review", reason: "対応 PR concordia #1 の確認を依頼。" },
      { id: "3", title: "作業", category: "work", reason: "実作業の候補として保持。" },
    ] },
    { project: "Actio", entries: [], error: "timeout" },
    { project: "ICE", entries: [], error: "unavailable" },
    { project: "Empty", entries: [] },
  ],
  discoveryFailed: false, proposalCount: 1,
};
out.summary = [report, { ...report, discoveryFailed: true, projects: [], proposalCount: 0 }].map((r) => ({
  report: r, full: summarizeTriage(r), brief: summarizeTriage(r, false),
}));

// ---- 1 日分の読み取り (持ち時間の切れは C++ 版のテストで見る) ----
const binding = (projectId, over = {}) => ({
  repoPath: `/w/${projectId}`, project: projectId.toUpperCase(), projectId, ownerId: "owner", authMode: "loopback",
  subsidiaryId: null, teamId: null, ...over,
});
const scanBindings = [binding("p1"), binding("p2", { teamId: "team-a" }), binding("p3"), binding("p4"), binding("p5")];
const scanLists = {
  p1: [task({ id: "u1", title: "未達受け入れ条件: X", revision: "ru1" }), task({ id: "r1", title: "[確認] a #1", revision: "rr1", prs: ["a #1"] }),
    task({ id: "d1", body: "b", revision: "rd1", createdAt: "2026-12-02T00:00:00.000Z" }), task({ id: "k1", body: "b", revision: "rk1" }),
    task({ id: "u2", title: "未達受け入れ条件：Y", revision: "ru2" })],
  p2: "error",
  p3: [],
  p4: [task({ id: "w4", body: "w" })],
  p5: [task({ id: "d5", body: "c", revision: "rd5", createdAt: "2026-12-03T00:00:00.000Z" }), task({ id: "k5", body: "c", revision: "rk5" })],
};
async function runScan(bindingsResult) {
  const result = await scanTriage({
    date: "2026-12-14", now,
    bindings: async () => { if (bindingsResult === "error") throw new Error("down"); return bindingsResult; },
    list: async (b) => { const value = scanLists[b.projectId]; if (value === "error") throw new Error("Actio read timed out"); return value; },
  });
  return normalizeIds(plain(result));
}
out.scan = {
  bindings: scanBindings, lists: scanLists, now, date: "2026-12-14",
  keys: scanBindings.map((b) => triageBindingKey(b)).concat([triageBindingKey(binding("x", { teamId: "t", subsidiaryId: "s" }))]),
  result: await runScan(scanBindings),
  discovery_failed: await runScan("error"),
};

// ---- DB の口 (node:sqlite) ----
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

// ---- 表の読み書き ----
{
  const raw = new DatabaseSync(":memory:");
  const repo = new TriageRepository(dbPort(raw));
  const steps = [];
  const step = async (op, args, fn) => {
    try { steps.push({ op, args, result: plain(await fn()) }); } catch (e) { steps.push({ op, args, error: errorOf(e) }); }
  };
  const plan = (id, items) => ({ id, date: "2026-12-14", project: "P1", bindingKey: '["p1","owner",null,null]', label: "重複", items });
  const plans = [
    plan("plan-a", [{ task: { id: "t1", title: "T1", revision: "r1" }, reason: "x" }, { task: { id: "t2", title: "T2", revision: "r2" }, keep: { id: "t0", title: "T0", revision: "r0" }, reason: "y" }]),
    plan("plan-b", [{ task: { id: "t3", title: "T3", revision: "r3" }, reason: "z" }]),
  ];
  const items = (prefix, n) => Array.from({ length: n }, (_, i) => ({
    id: `${prefix}-${String(i).padStart(3, "0")}`, title: `${prefix} ${i}`, revision: "a".repeat(63) + (i % 10), prs: i % 2 ? [`o/r #${i}`] : [],
  }));
  const confirmations = [
    { name: "Zeta", bindingKey: '["p9","owner",null,null]', items: items("z", 3) },
    { name: "Alpha", bindingKey: '["p1","owner",null,null]', items: items("a", 27) },
    { name: "Alpha", bindingKey: '["p2","owner","team-a",null]', items: [], error: "timeout" },
  ];
  const dayReport = { date: "2026-12-14", projects: [{ project: "P1", entries: [] }], discoveryFailed: false, proposalCount: 2 };
  await step("checksheetDay", [null], () => repo.checksheetDay());
  await step("day", [null], () => repo.day());
  await step("reserve", ["2026-12-14", 100], () => repo.reserve("2026-12-14", 100));
  await step("reserve", ["2026-12-14", 200], () => repo.reserve("2026-12-14", 200));
  await step("checksheetDay", ["2026-12-14"], () => repo.checksheetDay("2026-12-14"));
  await step("day", ["2026-12-14"], () => repo.day("2026-12-14"));
  await step("claimDelivery", ["2026-12-14"], () => repo.claimDelivery("2026-12-14"));
  await step("save", [dayReport, plans, confirmations], () => repo.save(dayReport, plans, confirmations));
  await step("reserve", ["2026-12-13", 50], () => repo.reserve("2026-12-13", 50));
  await step("checksheetDay", [null], () => repo.checksheetDay());
  await step("checksheetDay", ["2026-12-13"], () => repo.checksheetDay("2026-12-13"));
  await step("checksheetDay", ["2026-12-01"], () => repo.checksheetDay("2026-12-01"));
  await step("day", [null], () => repo.day());
  await step("proposals", ["2026-12-14"], () => repo.proposals("2026-12-14"));
  await step("approved", [], () => repo.approved());
  await step("claimDelivery", ["2026-12-14"], () => repo.claimDelivery("2026-12-14"));
  await step("claimDelivery", ["2026-12-14"], () => repo.claimDelivery("2026-12-14"));
  await step("sent", ["2026-12-14"], () => repo.sent("2026-12-14"));
  await step("claimCard", ["plan-a"], () => repo.claimCard("plan-a", async () => 7));
  await step("claimCard", ["plan-a"], () => repo.claimCard("plan-a", async () => 8));
  await step("decide", ["plan-a", "123456789012345678", "approved"], () => repo.decide(7, "123456789012345678", "approved", async () => undefined));
  await step("decide", ["plan-a", "x", "held"], () => repo.decide(7, "x", "held", async () => undefined));
  await step("claimResultNotice", ["plan-a"], () => repo.claimResultNotice("plan-a"));
  await step("approved", [], () => repo.approved());
  await step("claimApplication", ["plan-a"], () => repo.claimApplication("plan-a"));
  await step("claimApplication", ["plan-a"], () => repo.claimApplication("plan-a"));
  await step("claimWrite", ['["p1","owner",null,null]', { id: "t1", revision: "r1" }], () => repo.claimWrite('["p1","owner",null,null]', { id: "t1", revision: "r1" }));
  await step("claimWrite", ['["p1","owner",null,null]', { id: "t1", revision: "r1" }], () => repo.claimWrite('["p1","owner",null,null]', { id: "t1", revision: "r1" }));
  await step("releaseUnchangedWrite", ['["p1","owner",null,null]', { id: "t1", revision: "r1" }], () => repo.releaseUnchangedWrite('["p1","owner",null,null]', { id: "t1", revision: "r1" }));
  await step("claimWrite", ['["p1","owner",null,null]', { id: "t1", revision: "r1" }], () => repo.claimWrite('["p1","owner",null,null]', { id: "t1", revision: "r1" }));
  await step("recordResults", ["plan-a", { t1: "cancelled" }, false], () => repo.recordResults("plan-a", { t1: "cancelled" }, false));
  await step("recordResults", ["plan-a", { t1: "cancelled", t2: "changed" }, true], () => repo.recordResults("plan-a", { t1: "cancelled", t2: "changed" }, true));
  await step("recordResults", ["plan-b", { t3: "unknown" }, true], () => repo.recordResults("plan-b", { t3: "unknown" }, true));
  await step("claimResultNotice", ["plan-a"], () => repo.claimResultNotice("plan-a"));
  await step("claimResultNotice", ["plan-a"], () => repo.claimResultNotice("plan-a"));
  await step("proposals", ["2026-12-14"], () => repo.proposals("2026-12-14"));
  const sheet = repo.confirmations;
  const projects = () => sheet.projects("2026-12-14", new Set());
  await step("projects", ["2026-12-14", []], projects);
  const ids = (await projects()).map((p) => p.id);
  await step("page", ["2026-12-14", ids[0], 0, []], () => sheet.page("2026-12-14", ids[0], 0, new Set()));
  await step("page", ["2026-12-14", ids[0], 1, []], () => sheet.page("2026-12-14", ids[0], 1, new Set()));
  await step("page", ["2026-12-14", ids[0], 2, []], () => sheet.page("2026-12-14", ids[0], 2, new Set()));
  await step("page", ["2026-12-13", ids[0], 0, []], () => sheet.page("2026-12-13", ids[0], 0, new Set()));
  await step("page", ["2026-12-14", 999, 0, []], () => sheet.page("2026-12-14", 999, 0, new Set()));
  const rev = (i) => "a".repeat(63) + (i % 10);
  const selections = [
    { taskId: "a-000", revision: rev(0), action: "confirmed", note: "" },
    { taskId: "a-001", revision: rev(1), action: "problem", note: "直す" },
    { taskId: "a-002", revision: rev(9), action: "confirmed", note: "" },
    { taskId: "z-000", revision: rev(0), action: "confirmed", note: "" },
    { taskId: "nope", revision: rev(0), action: "confirmed", note: "" },
  ];
  await step("submit", ["2026-12-14", ids[0], selections, "local-admin", 1000], () => sheet.submit("2026-12-14", ids[0], selections, "local-admin", 1000));
  await step("submit", ["2026-12-14", ids[0], selections.slice(0, 1), "web:o:u", 1001], () => sheet.submit("2026-12-14", ids[0], selections.slice(0, 1), "web:o:u", 1001));
  await step("submit", ["2026-12-13", ids[0], selections.slice(2, 3), "local-admin", 1002], () => sheet.submit("2026-12-13", ids[0], selections.slice(2, 3), "local-admin", 1002));
  await step("queued", [], () => sheet.queued());
  const queued = await sheet.queued();
  await step("claim", [queued[0].id], () => sheet.claim(queued[0].id));
  await step("claim", [queued[0].id], () => sheet.claim(queued[0].id));
  await step("projects", ["2026-12-14", []], projects);
  await step("projects", ["2026-12-14", [queued[0].id]], () => sheet.projects("2026-12-14", new Set([queued[0].id])));
  await step("page", ["2026-12-14", ids[0], 0, [queued[0].id]], () => sheet.page("2026-12-14", ids[0], 0, new Set([queued[0].id])));
  await step("page", ["2026-12-14", ids[0], 0, []], () => sheet.page("2026-12-14", ids[0], 0, new Set()));
  await step("finish", [queued[0].id, "done"], () => sheet.finish(queued[0].id, "done"));
  await step("claim", [queued[1].id], () => sheet.claim(queued[1].id));
  await step("finish", [queued[1].id, "changed"], () => sheet.finish(queued[1].id, "changed"));
  await step("queued", [], () => sheet.queued());
  await step("submit", ["2026-12-14", ids[0], selections.slice(0, 2), "local-admin", 1003], () => sheet.submit("2026-12-14", ids[0], selections.slice(0, 2), "local-admin", 1003));
  await step("projects", ["2026-12-14", []], projects);
  await step("page", ["2026-12-14", ids[0], 0, []], () => sheet.page("2026-12-14", ids[0], 0, new Set()));
  out.repository = normalizeIds(steps);
}

// ---- 偽の Actio (台本の store。一覧・1 件・PATCH) ----
function fakeActio(tasks, { failPatch = new Set(), updatedAt = "2026-12-14T01:00:00.000Z" } = {}) {
  const store = new Map(tasks.map((t) => [t.id, structuredClone(t)]));
  const requests = [];
  const transport = {
    async request(b, method, path, body) {
      requests.push({ method, path, body: body ?? null, actingFor: actingForHeaders()["x-actio-acting-for"] ?? null, project: b.projectId });
      const url = new URL(path, "http://actio");
      if (method === "GET" && url.pathname === "/api/tasks") {
        const listed = [...store.values()].filter((t) => t.projectId === url.searchParams.get("project")
          && (!url.searchParams.get("status") || t.status === url.searchParams.get("status")));
        return { tasks: structuredClone(listed) };
      }
      const id = decodeURIComponent(url.pathname.slice("/api/tasks/".length));
      const current = store.get(id);
      if (!current) throw new Error("Actio task request rejected (404)");
      if (method === "PATCH") {
        Object.assign(current, body, { updatedAt });
        if (failPatch.has(id)) throw new Error("Actio task request outcome unknown; reconcile using the same task identity");
      }
      return { task: structuredClone(current) };
    },
  };
  return { store, requests, transport };
}

// ---- Actio の口 (listForTriage・cancelTriagedTask・recordConfirmation・listForOverview) ----
{
  const b = binding("p1");
  const base = [
    actioTask({ id: "a1", projectId: "p1", title: "未達受け入れ条件: A" }),
    actioTask({ id: "a2", projectId: "p1", title: "[確認] concordia #2" }),
    actioTask({ id: "a3", projectId: "p1", pluginPayload: { working_session_id: "s-1" } }),
    actioTask({ id: "a4", projectId: "p1", status: "in_progress" }),
    actioTask({ id: "a5", projectId: "p1", ownerId: "someone" }),
    actioTask({ id: "a6", projectId: "p1", teamId: "team-x" }),
    actioTask({ id: "a7", projectId: "p1", source: null, pluginId: null, title: "古い記録" }),
    actioTask({ id: "b1", projectId: "p2" }),
  ];
  const client = {};
  {
    const fake = fakeActio(base);
    const result = await new ActioWorkflowClient(fake.transport).listForTriage(b, new AbortController().signal);
    client.list = { binding: b, tasks: base, result, requests: fake.requests };
  }
  {
    // 一覧が同じ ID を 2 度返す (ページの間に並びが変わった) ときは断る。偽の store は ID で持つので、一覧をそのまま返す口で
    const dup = [base[0], base[1], { ...base[0] }];
    const transport = { request: async () => ({ tasks: structuredClone(dup) }) };
    let result;
    try { result = { result: await new ActioWorkflowClient(transport).listForTriage(b, new AbortController().signal) }; } catch (e) { result = { error: errorOf(e) }; }
    client.list_duplicate = { binding: b, tasks: dup, ...result };
  }
  const triaged = (t) => triageTask(t);
  const cancel = async (name, tasks, proposalOf, options = {}) => {
    const fake = fakeActio(tasks, options);
    const proposal = proposalOf(Object.fromEntries(tasks.map((t) => [t.id, triaged(t)])));
    let result;
    try { result = await new ActioWorkflowClient(fake.transport).cancelTriagedTask(b, proposal, "Concordia 棚卸し 2026-12-14 / plan (承認者 x)"); } catch (e) { result = `error: ${errorOf(e)}`; }
    return { name, binding: b, tasks, proposal, failPatch: [...(options.failPatch ?? [])], result, requests: fake.requests };
  };
  const pick = (t) => ({ id: t.id, title: t.title, revision: t.revision });
  const keepTask = actioTask({ id: "k1", projectId: "p1", description: "同じ" });
  const dupTask = actioTask({ id: "d1", projectId: "p1", description: "同じ" });
  client.cancel = [
    await cancel("plain", [base[0]], (m) => ({ task: pick(m.a1), reason: "理由" })),
    await cancel("keep", [keepTask, dupTask], (m) => ({ task: pick(m.d1), keep: pick(m.k1), reason: "重複" })),
    await cancel("keep_changed", [keepTask, dupTask], (m) => ({ task: pick(m.d1), keep: { ...pick(m.k1), revision: "old" }, reason: "重複" })),
    await cancel("revision_changed", [base[0]], (m) => ({ task: { ...pick(m.a1), revision: "old" }, reason: "理由" })),
    await cancel("patch_unknown", [base[0]], (m) => ({ task: pick(m.a1), reason: "理由" }), { failPatch: new Set(["a1"]) }),
    await cancel("out_of_scope", [base[4]], (m) => ({ task: pick(m.a5), reason: "理由" })),
  ];
  const record = async (name, tasks, targetOf, d, { owns = true, failPatch = new Set() } = {}) => {
    const fake = fakeActio(tasks, { failPatch });
    const t = targetOf(Object.fromEntries(tasks.map((x) => [x.id, triaged(x)])));
    let result;
    try { result = await new ActioWorkflowClient(fake.transport).recordConfirmation(b, t, d, () => owns); } catch (e) { result = `error: ${errorOf(e)}`; }
    return { name, binding: b, tasks, target: t, decision: d, owns, failPatch: [...failPatch], result, requests: fake.requests };
  };
  client.record = [
    await record("confirmed", [base[1]], (m) => pick(m.a2), decision({ id: "dec-a" })),
    await record("problem", [base[1]], (m) => pick(m.a2), decision({ id: "dec-b", action: "problem", note: "違う" })),
    await record("changed", [base[1]], (m) => ({ ...pick(m.a2), revision: "old" }), decision({})),
    await record("not_owner", [base[1]], (m) => pick(m.a2), decision({}), { owns: false }),
    await record("patch_unknown", [base[1]], (m) => pick(m.a2), decision({}), { failPatch: new Set(["a2"]) }),
    await record("not_review", [base[0]], (m) => pick(m.a1), decision({})),
  ];
  client.overview_page_failure = [[0, "actio_read_timeout"], [1, "actio_read_timeout"], [2, "actio_unreachable"], [1, "actio_response_invalid"],
    [1, "actio_scope_denied"], [3, "actio_outcome_unknown"]].map(([pages, code]) => ({ pages, code, result: overviewPageFailure(pages, code) ?? null }));
  out.client = client;
}

// ---- 動き (読み取り → チェックシート → 承認 → cancelled) ----
{
  const raw = new DatabaseSync(":memory:");
  const repo = new TriageRepository(dbPort(raw));
  const tasks = [
    actioTask({ id: "c1", projectId: "p1", title: "未達受け入れ条件: 一", createdAt: "2026-12-01T00:00:00.000Z" }),
    actioTask({ id: "c2", projectId: "p1", title: "未達受け入れ条件: 二", createdAt: "2026-12-02T00:00:00.000Z" }),
    actioTask({ id: "c3", projectId: "p1", title: "[確認] concordia #3", createdAt: "2026-12-03T00:00:00.000Z" }),
    actioTask({ id: "c4", projectId: "p1", title: "作業", description: "同じ本文", createdAt: "2026-12-04T00:00:00.000Z" }),
    actioTask({ id: "c5", projectId: "p1", title: "作業", description: "同じ本文", createdAt: "2026-12-05T00:00:00.000Z" }),
    actioTask({ id: "c6", projectId: "p1", title: "放置", updatedAt: "2026-11-01T00:00:00.000Z" }),
    actioTask({ id: "e1", projectId: "p2", title: "[確認] other #1" }),
    actioTask({ id: "s1", projectId: "p3", title: "未達受け入れ条件: 子会社" }),
  ];
  const fake = fakeActio(tasks);
  const bindings = [binding("p1"), binding("p2"), binding("p3", { subsidiaryId: "sub-1", teamId: "team-s" })];
  const at = Date.parse("2026-12-14T00:30:00.000Z");
  const warnings = [];
  const runtime = createTriageRuntime({
    repository: repo, bindings: async () => bindings, client: new ActioWorkflowClient(fake.transport),
    canRun: () => true, now: () => at, warn: (m) => warnings.push(m),
  });
  const flow = { bindings, tasks, now: at, steps: [] };
  const record = (op, value) => flow.steps.push({ op, result: plain(value) });
  record("read_empty", await runtime.read());
  const date = await runtime.run();
  record("run", date);
  for (let i = 0; i < 200 && !(await repo.day(date))?.report; i++) await new Promise((r) => setTimeout(r, 10));
  record("run_again", await runtime.run());
  record("read", await runtime.read());
  record("read_missing", await runtime.read("2026-12-01"));
  const sheet = await runtime.checksheet();
  record("checksheet", sheet);
  const p1 = sheet.projects.find((p) => p.name === "P1");
  const page = await runtime.confirmationPage(date, p1.id, 0);
  record("page", page);
  record("submit", await runtime.submitConfirmations(date, p1.id, [
    { taskId: "c3", revision: page[0].revision, action: "confirmed", note: "" },
    { taskId: "c3x", revision: page[0].revision, action: "problem", note: "x" },
  ], "web:org-1:user-1"));
  const proposals = await repo.proposals(date);
  // 未達の整理案を承認、重複の整理案を保留 (C++ 版はカードを取ってから整理案の ID で判断する)
  const unmet = proposals.find((p) => p.plan.label === "自動生成の未達記録");
  const duplicate = proposals.find((p) => p.plan.label === "重複");
  await repo.claimCard(unmet.plan.id, async () => 1);
  await repo.claimCard(duplicate.plan.id, async () => 2);
  record("decide_approve", await repo.decide(1, "123456789012345678", "approved", async () => undefined));
  record("decide_hold", await repo.decide(2, "web:org-1:user-1", "held", async () => undefined));
  flow.decisions = [{ label: "自動生成の未達記録", actor: "123456789012345678", decision: "approved" }, { label: "重複", actor: "web:org-1:user-1", decision: "held" }];
  const requestsBefore = fake.requests.length;
  const stop = runtime.start();
  await new Promise((r) => setTimeout(r, 6500));
  await stop();
  flow.applied_requests = fake.requests.slice(requestsBefore);
  flow.scan_requests = fake.requests.slice(0, requestsBefore);
  record("read_after", await runtime.read());
  record("checksheet_after", await runtime.checksheet());
  record("page_after", await runtime.confirmationPage(date, p1.id, 0));
  flow.store_after = [...fake.store.values()];
  flow.warnings = warnings;
  out.flow = normalizeIds(flow);
}

// ---- 案内の文 ----
out.notice = [[null], ["https://cc.example.com"], ["https://cc.example.com/"]].map(([base]) => ({
  date: "2026-12-14", web_base: base, result: confirmationChecksheetNotice("2026-12-14", base ?? undefined),
}));

// ---- 口 (偽の runtime / store で答えを書き出す) ----
function match(pattern, path) {
  const a = pattern.split("/").filter(Boolean);
  const b = path.split("/").filter(Boolean);
  if (a.length !== b.length) return null;
  const params = {};
  for (let i = 0; i < a.length; i++) {
    if (a[i].startsWith(":")) params[a[i].slice(1)] = decodeURIComponent(b[i]);
    else if (a[i] !== b[i]) return null;
  }
  return params;
}
async function call(app, request) {
  const url = new URL(request.target, request.url ?? "http://localhost:4100");
  const headers = Object.fromEntries(Object.entries(request.headers ?? {}).map(([k, v]) => [k.toLowerCase(), v]));
  const path = url.pathname.replace(/\/+$/, "") || "/";
  const route = app.routes.find((r) => r.method === request.method && match(r.path, path));
  if (!route) return { status: 404, body: "404 Not Found", headers: {} };
  const vars = { ...(request.vars ?? {}) };
  const responseHeaders = {};
  const c = {
    req: {
      method: request.method, url: url.href, routePath: route.path,
      query: (k) => url.searchParams.get(k) ?? undefined,
      param: (k) => match(route.path, path)[k],
      header: (k) => headers[k.toLowerCase()],
      json: async () => JSON.parse(request.body ?? ""),
    },
    header: (k, v) => { responseHeaders[k.toLowerCase()] = v; },
    json: (body, status = 200) => ({ status, body, headers: { ...responseHeaders } }),
    get: (k) => vars[k],
    set: (k, v) => { vars[k] = v; },
  };
  const middleware = app.middleware.flatMap((m) => m.handlers);
  // middleware は next() の後に何も返さない (Hono は c.res を使う) ので、奥の答えを持ち上げる
  const run = async (index) => {
    if (index >= middleware.length) return route.handler(c);
    let inner;
    const result = await middleware[index](c, async () => { inner = await run(index + 1); });
    return result ?? inner;
  };
  try {
    const result = await run(0);
    return result ?? { status: 404, body: null, headers: responseHeaders };
  } catch (error) {
    if (!app.errorHandler) throw error;
    return app.errorHandler(error, c);
  }
}

{
  const calls = [];
  const fakeRuntime = {
    async read(date) { calls.push({ fn: "read", args: [date ?? null] }); return date === "2026-12-01" ? null : { date: date ?? "2026-12-14", ok: true }; },
    async run() { calls.push({ fn: "run", args: [] }); return fakeRuntime.enabled ? "2026-12-14" : null; },
    async checksheet(date) { calls.push({ fn: "checksheet", args: [date ?? null] }); return date === "2026-12-01" ? null : { date: date ?? "2026-12-14" }; },
    async confirmationPage(date, project, page) { calls.push({ fn: "confirmationPage", args: [date, project, page] }); return project === 9 ? null : [{ taskId: "t", page }]; },
    async submitConfirmations(date, project, selections, actor) {
      calls.push({ fn: "submitConfirmations", args: [date, project, selections, actor] });
      return project === 9 ? null : selections.length - 1;
    },
    enabled: true,
  };
  const triage = taskflowTriageRouter(fakeRuntime);
  const local = (c) => c.req.header("x-test-local") === "1";
  const confirmations = taskflowConfirmationsRouter(fakeRuntime, local);
  const rev = "b".repeat(64);
  const json = { "content-type": "application/json" };
  const sameOrigin = { ...json, "sec-fetch-site": "same-origin", origin: "http://localhost:4100", host: "localhost:4100", "x-test-local": "1" };
  const identity = { concordiaWebIdentity: { userId: "user-1", organizationId: "org-1", organizationRole: "admin" } };
  const member = { concordiaWebIdentity: { userId: "user-2", organizationId: "org-1", organizationRole: "member" } };
  const publicOrigin = { ...json, "sec-fetch-site": "same-origin", origin: "https://cc.example.com", host: "cc.example.com" };
  const body = (value) => JSON.stringify(value);
  const confirmed = (taskId = "t1") => ({ taskId, revision: rev, action: "confirmed", note: "" });
  const triageRequests = [
    { method: "GET", target: "/" }, { method: "GET", target: "/?date=2026-12-13" }, { method: "GET", target: "/?date=2026-12-01" },
    { method: "GET", target: "/?date=2026-1-01" }, { method: "GET", target: "/?date=" }, { method: "GET", target: "/?date=x2026-12-01" },
    { method: "POST", target: "/run" }, { method: "POST", target: "/run", disabled: true },
  ];
  const confirmationRequests = [
    { method: "GET", target: "/", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/" },
    { method: "GET", target: "/", vars: member },
    { method: "GET", target: "/", vars: identity },
    { method: "GET", target: "/?date=2026-12-13", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/?date=2026-12-01", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/?date=bad", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/?date=", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=2", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=-1", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=1.5", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=0x10", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=%201%20", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=360287970189639", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/3?page=360287970189640", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/0", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/abc", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/1e1", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-14/projects/9", headers: { "x-test-local": "1" } },
    { method: "GET", target: "/2026-12-1/projects/3", headers: { "x-test-local": "1" } },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [confirmed(), { taskId: "t2", revision: rev, action: "problem", note: "  直す  " }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: { ...publicOrigin }, vars: identity, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: { ...publicOrigin, origin: "http://cc.example.com" }, vars: identity, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: { ...sameOrigin, "sec-fetch-site": "same-site" }, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: { ...sameOrigin, origin: undefined }, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: { ...sameOrigin, "content-type": "text/plain" }, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: { ...sameOrigin, "content-type": "Application/JSON; charset=utf-8" }, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: "{" },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [confirmed(), confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: Array.from({ length: 26 }, (_, i) => confirmed(`t${i}`)) }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: Array.from({ length: 25 }, (_, i) => confirmed(`t${i}`)) }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), note: "x" }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), action: "problem", note: "   " }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), action: "problem", note: "x".repeat(1001) }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), action: "problem", note: ` ${"x".repeat(1000)} ` }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), action: "other" }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), revision: "B".repeat(64) }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), taskId: "" }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), taskId: "x".repeat(129) }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ ...confirmed(), extra: 1 }] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [confirmed()], extra: 1 }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: sameOrigin, body: body({ selections: [{ taskId: "t1", revision: rev, action: "confirmed" }] }) },
    { method: "POST", target: "/2026-12-14/projects/9", headers: sameOrigin, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/x", headers: sameOrigin, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: { ...sameOrigin, "x-test-local": undefined }, body: body({ selections: [confirmed()] }) },
    { method: "POST", target: "/2026-12-14/projects/3", headers: publicOrigin, vars: member, body: body({ selections: [confirmed()] }) },
  ];
  const clean = (r) => ({ ...r, headers: Object.fromEntries(Object.entries(r.headers ?? {}).filter(([, v]) => v !== undefined)) });
  const run = async (app, requests) => {
    const results = [];
    for (const request of requests) {
      calls.length = 0;
      fakeRuntime.enabled = !request.disabled;
      const response = await call(app, clean(request));
      results.push({ request: clean(request), status: response.status, body: response.body, cache: response.headers?.["cache-control"] ?? null, calls: plain(calls) });
    }
    return results;
  };
  out.routes = { triage: await run(triage, triageRequests), confirmations: await run(confirmations, confirmationRequests) };
}

// ---- 一覧 (GET /overview。本物の ActioTaskStore に偽の Actio と、何も紐付かない実行の状態) ----
{
  const { ActioTaskStore } = await load("taskflow/actio-store.ts");
  const ob = (projectId, over = {}) => binding(projectId, over);
  const bindings = [ob("p1"), ob("p2"), ob("p3", { subsidiaryId: "sub-1", teamId: "t" }), ob("p4")];
  const tasks = [
    actioTask({ id: "o1", projectId: "p1", title: "b 作業", status: "open" }),
    actioTask({ id: "o2", projectId: "p1", title: "a 作業", status: "in_progress", pluginPayload: { kind: "調査", issued_by_session_id: "s-1", working_session_id: "s-2" } }),
    actioTask({ id: "o3", projectId: "p1", title: "c", status: "done", pluginPayload: null }),
    actioTask({ id: "o4", projectId: "p2", title: "Z", status: "blocked", pluginPayload: { kind: 5 } }),
    actioTask({ id: "o5", projectId: "p2", title: "y", status: "cancelled" }),
    actioTask({ id: "o6", projectId: "p3", title: "子会社", status: "open", teamId: "t", createdAt: "2026-12-09" }),
    actioTask({ id: "o7", projectId: "p4", title: "さくら", status: "open" }),
    actioTask({ id: "o8", projectId: "p4", title: "Apple", status: "open" }),
  ];
  const fake = fakeActio(tasks);
  const fresh = (id, subsidiaryId) => ({ status: "pending", subsidiary_id: subsidiaryId, source_session: null, assignee: null, owner: null,
    delegation_run_id: null, pr_number: null, memoria_task_id: null, actio_task_id: id, memoria_registration_state: "idle" });
  const registered = new Map();
  const state = {
    async registerActioReference(repoPath, reference, id, subsidiaryId) { registered.set(`${repoPath}\n${reference}`, fresh(id, subsidiaryId)); return fresh(id, subsidiaryId); },
    async find(key) { return registered.get(`${key.repoPath}\n${key.taskPath}`) ?? null; },
  };
  const fixed = Date.parse("2026-12-14T00:00:00.000Z");
  const store = new ActioTaskStore((scope) => bindings.filter((b) => !scope || !("project" in scope) || b.project.toLowerCase() === scope.project.toLowerCase()),
    new ActioWorkflowClient(fake.transport), state, async () => false, () => new Date(fixed));
  const app = taskflowRouter({
    store, state, sessions: { listSessions: async () => [] }, delegation: { recentRuns: async () => [] }, prs: { list: async () => [] },
  });
  const queries = ["", "?project=p1", "?project=%20P1%20", "?project=p2", "?status=pending", "?status=delegated", "?status=bad", "?status=",
    "?team_id=t", "?team_id=", "?head_office=1", "?head_office=0", "?head_office=true", "?subsidiary_id=sub-1", "?subsidiary_id=%20sub-1%20",
    "?subsidiary_id=", "?subsidiary_id=" + "x".repeat(121), "?subsidiary_id=sub-1&head_office=1", "?project=p1&status=done",
    "?project=nothing", "?project=p4"];
  const results = [];
  // 初めの読み取りは 400ms まで待つので、各範囲を一度読んでから比べる (写しの持ち方そのものは C++ 版のテストで見る)
  for (const query of queries) await call(app, { method: "GET", target: `/overview${query}` });
  await new Promise((r) => setTimeout(r, 300));
  for (const query of queries) {
    const response = await call(app, { method: "GET", target: `/overview${query}` });
    const responseBody = plain(response.body);
    if (responseBody && typeof responseBody === "object") delete responseBody.generated_at;
    results.push({ query, status: response.status, body: responseBody, cache: response.headers?.["cache-control"] ?? null });
  }
  out.overview = { bindings, tasks, now: fixed, results };

  // 失敗と途中までの読み取り: p5 は 1 ページ目で時間切れ、p6 は 2 ページ目で時間切れ (途中まで)、p7 は 2 ページ目で拒否 (途中までにしない)、
  // p8 はセッションの値が壊れている。後ろの範囲は前の範囲の写しを持たないので、失敗は refresh_error に出る
  const failBindings = [ob("p6"), ob("p5"), ob("p7"), ob("p8")];
  const failTasks = {
    p6: [[actioTask({ id: "f1", projectId: "p6", title: "一枚目" })], "Actio read timed out"],
    p5: ["Actio read connection failed"],
    p7: [[actioTask({ id: "f2", projectId: "p7", title: "一枚目" })], "Actio task request rejected (403)"],
    p8: [[actioTask({ id: "f3", projectId: "p8", pluginPayload: { working_session_id: 7 } })]],
  };
  const failTransport = {
    async request(b, method, path) {
      const url = new URL(path, "http://actio");
      const pages = failTasks[b.projectId];
      const index = Number(url.searchParams.get("cursor") ?? "0");
      const page = pages[index];
      if (typeof page === "string") throw new Error(page);
      return { tasks: structuredClone(page), nextCursor: index + 1 < pages.length ? String(index + 1) : null };
    },
  };
  const failStore = new ActioTaskStore((scope) => failBindings.filter((b) => !scope || !("project" in scope) || b.project.toLowerCase() === scope.project.toLowerCase()),
    new ActioWorkflowClient(failTransport), state, async () => false, () => new Date(fixed));
  const failApp = taskflowRouter({
    store: failStore, state, sessions: { listSessions: async () => [] }, delegation: { recentRuns: async () => [] }, prs: { list: async () => [] },
  });
  const failQueries = ["?project=p6", "?project=p5", "?project=p7", "?project=p8", ""];
  for (const query of failQueries) await call(failApp, { method: "GET", target: `/overview${query}` });
  await new Promise((r) => setTimeout(r, 300));
  const failures = [];
  for (const query of failQueries) {
    const response = await call(failApp, { method: "GET", target: `/overview${query}` });
    const responseBody = plain(response.body);
    if (responseBody && typeof responseBody === "object") delete responseBody.generated_at;
    failures.push({ query, status: response.status, body: responseBody });
  }
  out.overview_failures = { bindings: failBindings, pages: failTasks, now: fixed, results: failures };
}

process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
