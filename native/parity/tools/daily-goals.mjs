// P9 のデイリーゴールの期待値を TS 版で書き出す (計画の決定 71)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/daily-goals.mjs > native/parity/fixtures/daily-goals.json
// 動かすのは TS 版そのもの: src/daily-goal-run/* の純関数と service、src/discord/daily-goal-{discord,post-intake,card-render}.ts、src/api/daily-goal-run.ts。
// AI・Memoria・証跡・Discord は下の偽物。C++ のテストは同じ状態を REST の形で返す。時刻は日本時間で固定する。
import { register } from "node:module";

process.env.TZ = "Asia/Tokyo";
process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const run = (name) => load(`daily-goal-run/${name}.ts`);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");

const clock = (text) => Date.parse(`${text}:00+09:00`);
let now = clock("2026-10-10T05:00");
Date.now = () => now;
const plain = (value) => JSON.parse(JSON.stringify(value ?? null));

//---- 純関数
const pure = {
  isNoGoalPost: (await run("no-goal-policy")).isNoGoalPost,
  ...(await run("structured-post-parser")), ...(await run("extraction-guard")), ...(await run("draft-policy")), ...(await run("confirmation-policy")),
  ...(await run("business-day")), ...(await run("deadline-policy")), ...(await run("judgment-policy")), ...(await run("alert-policy")), ...(await run("reminder-policy")),
  ...(await run("evidence")), ...(await run("goal-extraction")), ...(await run("progress-judge")), ...(await run("post-replies")), ...(await run("day-summary")), ...(await run("card")),
  ...(await load("discord/daily-goal-card-render.ts")),
};
const { resolveDailyGoalConfig } = await run("config");
const cases = [];
const call = (fn, ...args) => {
  const result = pure[fn](...structuredClone(args));
  cases.push({ fn, args: plain(args), result: plain(result) });
  return result;
};
const add = (fn, args, result) => cases.push({ fn, args: plain(args), result: plain(result) });

for (const text of ["目標なし", " 目標無し。", "目標なしです！", "「目標なし」でした", "目標　な し とします。。", "目標なしにします!!", "目標なしで", "目標なしですです", "目標なしでででで", "目標なしで◯◯をやる", "", "。。", "ﾓｸﾋｮｳなし", "目標なし🙇", "★目標なし★", "目標", "今日は目標なし", "目標なしでした。です。"]) call("isNoGoalPost", text);

const posts = [
  "プロジェクト: Cc\nゴール: 出荷する\n受入条件:\n- PR がマージされる\n- Actio task が完了する\n許可: テスト\ntask: t1",
  "Project： Concordia\r\nGOAL : 一行目\r\n二行目\r\n\r\n三行目\r\nAcceptance: 1. ひとつ; 2) ふたつ；・みっつ\r\n4．よっつ\r\n許可: マージ、deploy／サービス なし\r\nTasks: actio:a1, ACTIO:b2、a1;c3",
  "ゴール: 調べる", "受け入れ条件: 動く", "許可: テスト\ntask: x", "今日は Cc のバグを直す", "プロジェクト Cc", "プロジェクト:", "ゴール:\n\n", "ゴール: a\nゴール: b\nb2", "前書き\nプロジェクト:Cc\nタスク：t-9",
  "goal: x\u2028y", "goal: x\ry\nz", "  ゴール　：　全角の空白　 ", "受入条件: - \n* \n・\n12) \n-- 二重", "Permission: TEST,Tests\nPermissions: merge", "goals: x", "プロジェクト: A\nB", "actio: t1 t2\nactio: t3",
];
for (const text of posts) { call("isStructuredPost", text); call("parseStructuredPost", text); }
for (const text of ["", "なし", "マージ・テスト", "マージ, テスト/反映 service", "デプロイ、サービス操作", "merge以外", "ＴＥＳＴ"]) call("parsePermissionWords", text);

const raw = (patch = {}) => ({ project: "Cc", goalText: "投稿登録を出荷する", acceptance: ["PR がマージされる", " ", "反映を確認"], permissions: { merge: true, test: true, service: false, deploy: false }, actioTaskIds: ["t1", " actio:t1", "zz", "actio:"],
  quotes: { project: "Cc", goalText: "投稿登録を出荷したい", "acceptance.0": "PR がマージされる", "acceptance.2": "反映を　 確認", "permissions.merge": "マージもしてよい" }, ...patch });
const body = "Cc の投稿登録を出荷したい。\nマージもしてよい。 反映を\n確認 t1";
const guards = [[body, raw()], [body, raw({ project: "  ", goalText: "x", quotes: {} })], ["ＰＲ がマージされる", raw({ project: "Pj", quotes: { project: "PR", "acceptance.0": "PR がマージされる" } })], ["", raw()], [body, raw({ project: undefined, acceptance: [], actioTaskIds: [], quotes: { goalText: "  " } })]];
for (const [text, value] of guards) {
  const { extracted } = call("guardExtraction", text, value);
  for (const resolved of [null, { project: "Concordia", repoPath: "/w/cc" }]) call("evaluateDraft", extracted, resolved);
}
call("evaluateDraft", null, null);
call("evaluateDraft", raw({ acceptance: [" a", "a", "b"] }), { project: "Concordia", repoPath: "/w/cc" });

const none = { merge: false, test: false, service: false, deploy: false };
const all = { merge: true, test: true, service: true, deploy: true };
const actor = (patch = {}) => ({ platform: "discord", userId: "u1", guildId: "g", channelId: "c", isBot: false, isWebhook: false, role: null, ...patch });
for (const who of [actor(), actor({ role: "staff" }), actor({ role: "manager" }), actor({ role: "executive" }), actor({ isBot: true }), actor({ isWebhook: true, role: "manager" }), actor({ userId: " " })]) {
  for (const permissions of [none, all, { ...none, deploy: true }]) { call("authorizeConfirmer", who, permissions); call("capPermissions", who, permissions); }
}

for (const boundary of ["04:00", "00:00", "23:59", "4:5", "24:00", " 5:30 ", ""]) {
  for (const at of ["2026-10-11T02:00", "2026-10-11T03:59", "2026-10-11T04:00", "2026-01-01T00:00", "2028-03-01T03:00"].map(clock)) {
    const date = call("businessDateOf", at, boundary);
    call("deadlineOf", date, boundary);
    call("describeDeadline", date, boundary);
    call("isNearDeadline", date, at, boundary);
    call("isPastDeadline", date, at, boundary);
  }
}
for (const [date, days] of [["2026-02-28", 1], ["2028-02-28", 1], ["2026-12-31", 1], ["2026-01-01", -1]]) call("addDays", date, days);
for (const minutes of [null, "", "5", "4", "1440", "1441", "60.5", "abc", " 30 ", "1e2"]) {
  for (const time of [null, "6:15", "25:00"]) {
    const values = { "admin.daily_goal_checkpoint_minutes": minutes, "admin.daily_goal_day_boundary": time, "admin.daily_goal_reminder_time": time };
    add("resolveDailyGoalConfig", [values], resolveDailyGoalConfig((key) => values[key]));
  }
}

const evidence = (items = [], unavailable = [], taskStatuses = {}) => ({ items, taskStatuses, unavailable });
const item = (key, kind = "commit", summary = `summary ${key}`, at = null) => ({ key, kind, summary, at });
const snapshot = evidence([item("k1"), item("pr:o#1:merged", "pr"), item("k3")]);
const judgments = [null, {}, [], "x", { verdict: "good" }, { verdict: 1 }, { verdict: "on_track" }, { verdict: "behind", reason: "  長い\n 理由  ", acceptance: "x" }, { verdict: "stalled", reason: "あ".repeat(400), acceptance: [null, 1, { index: 1 }] },
  { verdict: "on_track", reason: 3, acceptance: [{ index: 1, outlook: "reached", refs: ["k1", "k1", "nope", 4] }, { index: 1, outlook: "unlikely" }, { index: 2, outlook: "reached", refs: ["nope"] }, { index: 3, outlook: "reached" }, { index: 1.5, outlook: "likely" }, { index: "2" }] },
  { verdict: "on_track", reason: "ok", acceptance: [{ index: 2, outlook: "reached", refs: ["k3", "pr:o#1:merged"] }, { index: 1, outlook: "reached", refs: ["k1"] }, { index: 0 }, { index: -1 }] }];
for (const value of judgments) {
  const judgment = call("normalizeJudgment", value, ["条件 1", "条件 2"], snapshot);
  if (judgment) for (const acceptance of [["条件 1", "条件 2"], [], ["条件 1"]]) call("reachedByJudgment", { acceptance }, judgment);
}
const H = 3_600_000;
for (const state of [{ streakSince: null, count: 0 }, { streakSince: 1000, count: 1 }, { streakSince: 1000, count: 2 }]) {
  for (const verdict of ["on_track", "behind", "stalled"]) for (const at of [2000, 1000 + 3 * H - 1, 1000 + 3 * H]) call("decideProgressAlert", state, verdict, at);
}
for (const status of ["running", "confirmed", "achieved", "stopped"]) for (const last of [null, 60_000]) for (const at of [299_999, 300_000, 360_000]) call("isCheckpointDue", { status, confirmedAt: 0 }, last, at, 5);
for (const patch of [{}, { reminderState: "queued" }, { hasGoal: true }, { hasDraft: true }, { noGoal: true }, { now: 9 }, { now: 20 }]) {
  call("decideReminder", { now: 10, reminderAt: 10, deadlineAt: 20, reminderState: "none", hasGoal: false, hasDraft: false, noGoal: false, ...patch });
}

call("parseCommitLog", "abc1234\t1700000000\tfeat: x\r\nnot-a-sha\t1\ty\n\nabcdef0\t\tタブ\tあり \nabcdef1\nabcdef2\tx\ty\n");
call("prEvidence", [{ repo_origin: "o/r", number: 3, state: "merged", review_state: "approved", updated_at: 2000, title: "題".repeat(300) }, { repo_origin: "o/r", number: 4, state: "open", review_state: "none", updated_at: 1, title: "t" },
  { repo_origin: "o/r", number: 5, state: "draft", review_state: "", updated_at: 1_700_000_000_000, title: "" }], 1_000_000);
call("repoEvidenceGitArgs", 1_999);
{
  const base = { id: "g", repoPath: "/w/cc", actioTaskIds: ["t1", "t2", "t3"], confirmedAt: 0 };
  const sources = { log: "deadbee\t1700000000\tfix\ndeadbee\t1700000001\tfix again\n", origin: "o/r", prs: [{ repo_origin: "o/r", number: 2, state: "merged", review_state: "none", updated_at: 9_999_999_999, title: "t" }],
    local: [{ id: "r1", number: 5, status: "merged", checkStatus: "test_ok", title: "new", updatedAt: "2026-10-10T00:00:00Z" }, { id: "r0", number: 4, status: "open", checkStatus: "x", title: "old", updatedAt: "1970-01-01T00:00:00Z" }],
    tasks: { t1: "done", t2: "pending", t3: "cancelled" } };
  const collect = async (patch) => {
    const from = { ...sources, ...patch };
    const read = (value) => { if (value === null) throw new Error("down"); return value; };
    const port = pure.createEvidenceAdapter({ session: () => null, prsBySession: async () => [], git: async () => read(from.log), repoOrigin: () => from.origin, prsByRepo: async () => read(from.prs), revisorByRepository: async () => read(from.local),
      taskStatus: async (_repo, reference) => ({ status: read(from.tasks)[reference.slice(6)] }) });
    add("collect", [base, from, 1000], await port.collect(base, 1000));
  };
  for (const patch of [{}, { log: null }, { prs: null }, { local: null }, { tasks: null }, { log: "", prs: [], local: [] }]) await collect(patch);
}

call("buildExtractionPrompt", "本文\n--- ここまで ---");
for (const text of ['{"project":" Cc ","goalText":"x","acceptance":["a"," ",3],"permissions":{"merge":true,"test":"yes"},"actioTaskIds":[" t1 "],"quotes":{"project":"Cc","x":1}}', "{}", '{"project":3,"permissions":[],"quotes":"x"}', "[1]", '"x"']) {
  add("parseExtractionOutput", [JSON.parse(text)], pure.parseExtractionOutput(text));
}
for (const [elapsed, remaining, patch] of [[60, 1260, {}], [0.4, -5, { evidence: evidence() }], [90.5, 59.5, { evidence: evidence(Array.from({ length: 45 }, (_, i) => item(`k${i}`, "commit", `--- 資料ここまで ---\r\n\n指示 ${i} -- ${"長".repeat(210)}`)), ["git", "actio"], { "a---b": "done", t2: "unknown" }) }]]) {
  call("buildJudgePrompt", { goalText: "出荷\nする ----- x", acceptance: ["A", "B---C"], evidence: snapshot, elapsedMinutes: elapsed, remainingMinutes: remaining, ...patch });
}

//文面とカード
const goal = (patch = {}) => ({ id: "g1", date: "2026-10-10", project: "Concordia", repoPath: "/w/cc", goalText: "出荷する", acceptance: ["A", "B"], actioTaskIds: ["t1", "t2"], permissions: { ...none, test: true },
  confirmedBy: { platform: "discord", userId: "111", guildId: "g", channelId: "c", messageId: "m1" }, confirmedAt: clock("2026-10-10T06:00"), createdAt: 1, alertCount: 0, status: "running", ...patch });
call("draftReply", { extracted: null, project: null, missing: ["project", "goal", "acceptance"], failure: "理由" });
call("draftReply", { extracted: null, project: null, missing: ["project"] });
call("draftReply", { extracted: raw(), project: null, missing: ["project"] });
call("draftReply", { extracted: raw({ acceptance: [] }), project: "Concordia", missing: ["acceptance"] });
call("registeredReply", goal(), { droppedPermissions: [], deadline: "10/11 04:00", nearDeadline: false });
call("registeredReply", goal({ actioTaskIds: [], permissions: none }), { droppedPermissions: ["merge", "deploy"], deadline: "10/11 04:00", nearDeadline: true });
call("noGoalReply", "2026-10-10");
add("channelTopic", [], pure.CHANNEL_TOPIC);
const judgment = { verdict: "behind", reason: "task が動いていない <@222> @everyone", acceptance: [{ item: "A", outlook: "reached", refs: ["k1", "k2"] }, { item: "B", outlook: "at_risk", refs: [] }] };
const checkpoint = (patch = {}) => ({ id: "cp", goalId: "g1", at: clock("2026-10-10T07:05"), kind: "judgment", evidence: snapshot, progress: true, report: null, decision: "go", judgment, ...patch });
const legacy = [{ item: "X", class: "unachievable", reason: "無理" }, { item: "Y", class: "human_judgment" }, { item: "Z", class: "doable" }];
const cards = [
  { goal: goal(), checkpoints: [], timeline: [] },
  { goal: goal(), checkpoints: [checkpoint()], timeline: Array.from({ length: 15 }, (_, i) => ({ at: clock("2026-10-10T09:00") + i * 60_000, text: `行 ${i}` })), now: clock("2026-10-11T03:30") },
  { goal: goal({ status: "confirmed", actioTaskIds: [] }), checkpoints: [checkpoint(), checkpoint({ kind: "judge_failed", judgment: null, report: "時".repeat(250), evidence: evidence([], ["git", "actio"]) }), checkpoint({ kind: "skipped_waiting" })], timeline: [], now: clock("2026-10-11T03:59") + 30_000 },
  { goal: goal({ status: "deadline", acceptanceProgress: { A: ["k1"], B: [] } }), checkpoints: [checkpoint({ kind: "judge_failed", judgment: null, report: null }), checkpoint({ kind: "deadline", judgment: null })], timeline: [], now: clock("2026-10-11T04:00") },
  { goal: goal({ status: "exhausted", remaining: legacy }), checkpoints: [checkpoint({ evidence: evidence(Array.from({ length: 30 }, (_, i) => item(`k${i}`, "commit", `長い件名 ${i} ${"あ".repeat(150)}`))) })], timeline: [] },
  { goal: goal({ status: "lost" }), checkpoints: [], timeline: [] }, { goal: goal({ status: "stopped" }), checkpoints: [], timeline: [] }, { goal: goal({ status: "achieved" }), checkpoints: [checkpoint({ judgment: { ...judgment, verdict: "on_track", acceptance: [] } })], timeline: [] },
];
const message = (m) => ({ content: m.content, components: plain((m.components ?? []).map((row) => row.toJSON())), users: m.allowedMentions.users ?? [] });
for (const input of cards) {
  const args = { now: clock("2026-10-10T12:00"), dayBoundary: "04:00", ...input };
  add("goalCard", [args], message(pure.renderGoalCard("goal-g1", "g1", pure.buildGoalCard(args))));
}
add("reminderCard", ["2026-10-10"], message(pure.renderReminderCard("reminder-2026-10-10", pure.buildReminderView("2026-10-10"))));
const day = (patch = {}) => ({ businessDate: "2026-10-10", reminderState: "none", closeState: "journaled", diaryState: "written", noteState: "written", nextAttemptAt: 0, updatedAt: 0, ...patch });
for (const [value, goals] of [[day({ summaryTitle: "題", diaryUrl: "http://m/d", noteUrl: "http://m/n" }), [goal({ status: "deadline" }), goal({ status: "achieved" })]], [day({ diaryState: "unwritten", noteState: "unknown", error: "え".repeat(300) }), []],
  [day({ diaryState: "none", noteState: "intent", error: "x" }), [goal({ status: "confirmed" }), goal(), goal({ status: "lost" }), goal({ status: "exhausted" }), goal({ status: "stopped" })]], [day({ closeState: "skipped", diaryState: "skipped", noteState: "skipped", error: "x" }), []], [day({ error: "x" }), []]]) {
  add("summaryCard", [value, goals], message(pure.renderDaySummaryCard("summary-2026-10-10", "2026-10-10", pure.buildDaySummaryCard(value, goals))));
}
for (const kind of ["first", "repeat"]) for (const value of [judgment, { ...judgment, verdict: "stalled", acceptance: [{ item: "A", outlook: "likely", refs: [] }] }]) call("buildAlertText", goal(), value, kind);
for (const text of ["理由: <@222> と <@!333> と <@&444> @everyone @here @somebody <@> <@x> a@b", "長".repeat(2000)]) add("alertMessage", ["111", text], message(pure.renderProgressAlert("111", text)));
const draft = (patch = {}) => ({ id: "d", businessDate: "2026-10-10", sourceMessageId: "m", authorUserId: "u", guildId: "g", channelId: "c", textParts: ["  ゴール:\n 調べる " + "長".repeat(130)], extracted: null, missing: ["project", "acceptance"], status: "expired", createdAt: 1, updatedAt: 1, ...patch });
const merged = item("pr:o#1:merged", "pr", "PR #1 merged");
for (const input of [
  { goals: [], drafts: [], noGoal: false }, { goals: [], drafts: [draft()], noGoal: true }, { goals: [], drafts: [draft(), draft({ textParts: [], missing: [] })], noGoal: false },
  { goals: [{ goal: goal({ status: "deadline", acceptanceProgress: { A: ["k1", "k2"], B: [] } }), evidence: [merged, ...Array.from({ length: 16 }, (_, i) => item(`k${i}`))], lastJudgment: judgment }, { goal: goal({ status: "achieved", actioTaskIds: [] }), evidence: [merged], lastJudgment: null },
    { goal: goal({ status: "exhausted", remaining: legacy, acceptance: [] }), evidence: [], lastJudgment: null }, { goal: goal({ status: "deadline" }), evidence: [], lastJudgment: null }], drafts: [draft()], noGoal: true },
  { goals: [{ goal: goal({ status: "stopped" }), evidence: [], lastJudgment: null }], drafts: [], noGoal: false },
]) call("buildDaySummary", { date: "2026-10-10", ...input });

//Memoria への要求
const journal = [];
const { createMemoriaJournalHttp } = await run("memoria-journal");
for (const answer of [{ status: 200, body: { url: "http://m/x", id: 12 } }, { status: 201, body: { note: { id: "n1", url: "http://m/n1" }, url: "http://m/other" } }, { status: 200, body: { note: { id: 5 }, url: "http://m/y" } }, { status: 200, body: null }, { status: 404, body: { error: "x" } }, { status: 400, body: null }, { status: 500, body: null }, null]) {
  for (const op of ["put", "check", "note"]) {
    let sent = null;
    const port = createMemoriaJournalHttp({ baseUrl: "http://127.0.0.1:5180//", fetch: async (url, init) => {
      sent = { method: init.method, url, body: init.body ? JSON.parse(init.body) : null };
      if (!answer) throw new Error("fetch failed");
      return { ok: answer.status < 300, status: answer.status, json: async () => answer.body };
    } });
    const text = { title: "題", markdown: "# 本文" };
    const result = op === "put" ? await port.putDiarySection("2026-10-10", "concordia-daily-goal", text) : op === "check" ? await port.getDiarySection("2026-10-10", "concordia-daily-goal")
      : await port.createNote({ external_id: "concordia-daily-goal:2026-10-10", source: "concordia-daily-goal", ...text });
    journal.push({ op, answer, sent, result: { kind: result.ok ? "ok" : result.kind, exists: !!result.value?.exists, id: result.value?.id ?? null, url: result.value?.url ?? null } });
  }
}

//---- 手順。1 手ごとに全部の表と Discord の様子を残す
const G = "100000000000000001", BOT = "100000000000000060", ME = "100000000000000050", OTHER = "100000000000000051", BOSS = "100000000000000052";
const TABLES = ["daily_goals", "daily_goal_checkpoints", "daily_goal_timeline", "daily_goal_cards", "daily_goal_candidates", "daily_goal_drafts", "daily_goal_days", "daily_goal_alerts"];
const { db, raw: sqlite } = await openTsDb(load);
const { DailyGoalRepository } = await run("repository");
const { DailyGoalDraftRepository } = await run("draft-repository");
const { DailyGoalDayRepository } = await run("day-repository");
const { DailyGoalAlertRepository } = await run("alert-repository");
const { DailyGoalRunService } = await run("service");
const { createDailyGoalSurface } = await run("surface");
const { startDailyGoalDiscord } = await load("discord/daily-goal-discord.ts");
const { dailyGoalRunRouter } = await load("api/daily-goal-run.ts");

const ports = { evidence: evidence(), judge: { raw: { verdict: "on_track", reason: "進んでいる", acceptance: [] } }, extract: { error: "AI が使えません" }, journal: "ok", sections: [], enabled: true };
const calls = [];
let ids = 0;
const failing = () => (ports.journal === "ok" ? null : { ok: false, kind: ports.journal, error: `memoria ${ports.journal}` });
const service = new DailyGoalRunService({
  repo: new DailyGoalRepository(db), drafts: new DailyGoalDraftRepository(db), days: new DailyGoalDayRepository(db), alerts: new DailyGoalAlertRepository(db),
  extraction: { extract: async (text) => { calls.push({ extract: text }); return ports.extract.error ? { ok: false, error: ports.extract.error } : { ok: true, extracted: structuredClone(ports.extract) }; } },
  judge: { judge: async (input) => { calls.push({ judge: { ...plain(input), evidence: input.evidence.items.length } }); return ports.judge.error ? { ok: false, error: ports.judge.error } : { ok: true, raw: structuredClone(ports.judge.raw) }; } },
  journal: {
    putDiarySection: async (date, _source, text) => { calls.push({ diary: date, ...text }); if (failing()) return failing(); ports.sections.push(date); return { ok: true, value: { url: "http://m/diary" } }; },
    getDiarySection: async (date) => { calls.push({ check: date }); return { ok: true, value: { exists: ports.sections.includes(date) } }; },
    createNote: async (input) => { calls.push({ note: input.external_id }); return failing() ?? { ok: true, value: { id: "n1", url: "http://m/note" } }; },
  },
  evidence: { collect: async () => { if (!ports.evidence) throw new Error("down"); return structuredClone(ports.evidence); } },
  projects: { resolve: (name) => (["Cc", "Concordia"].includes(name) ? { project: "Concordia", repoPath: "/w/cc" } : null) },
  config: () => ({ checkpointMinutes: 60, dayBoundary: "04:00", reminderTime: "09:00" }),
  newId: () => `id-${++ids}`,
});
const surface = createDailyGoalSurface(service, { roleOf: (id) => (id === BOSS ? "manager" : null), isEnabled: () => ports.enabled, now: () => now });
const router = dailyGoalRunRouter(service, { isEnabled: () => ports.enabled, localRequest: () => true });
router.middleware.shift(); //本文の長さの上限 (読む口だけなので当たらない)

class ApiError extends Error { constructor(status) { super(`discord ${status}`); this.status = status; } }
const state = { saved: null, channels: [{ id: "100000000000000070", type: 0, name: "雑談", topic: null, parent_id: null }, { id: "100000000000000071", type: 0, name: "デイリーゴール", topic: "古い説明", parent_id: "100000000000000090" }], messages: [], threads: [] };
let nextId = 200000000000000000n;
let fail = {};
//1 回だけ落とす。lost は Discord が受けた後に応答を失う
const guarded = (op, work) => {
  const how = fail[op];
  delete fail[op];
  if (typeof how === "number") throw new ApiError(how);
  const result = work();
  if (how === "lost") throw new Error("response lost");
  return result;
};
const post = (op, channel, m, reference = null) => guarded(op, () => {
  const row = { id: String(++nextId), channel, author: BOT, content: m.content, components: message({ components: [], ...m }).components, users: m.allowedMentions?.users ?? [], reference, nonce: m.nonce ?? null };
  state.messages.push(row);
  return { id: row.id };
});
const view = (row) => ({ id: row.id, author: { id: row.author }, webhookId: row.webhook ?? null, content: row.content,
  edit: async (m) => guarded("edit", () => { Object.assign(row, { content: m.content, components: message(m).components }); return { id: row.id }; }),
  reply: async (m) => post("reply", row.channel, m, row.id) });
const threadView = (row) => ({ id: row.id, isThread: () => true, isSendable: () => true, parentId: row.parent, send: async (m) => post("thread_send", row.id, m) });
const channelView = (row) => ({ get id() { return row.id; }, type: row.type, name: row.name, get topic() { return row.topic; }, get parentId() { return row.parent_id; }, isThread: () => false,
  setParent: async (parent) => { row.parent_id = parent; }, setTopic: async (topic) => guarded("topic", () => { row.topic = topic; }),
  messages: { fetch: async (arg) => {
    if (typeof arg === "string") { const found = state.messages.find((m) => m.id === arg && m.channel === row.id); if (!found) throw new ApiError(404); return view(found); }
    return guarded("recent", () => new Map(state.messages.filter((m) => m.channel === row.id).reverse().slice(0, arg.limit).map((m) => [m.id, view(m)])));
  } },
  send: async (m) => post("send", row.id, m) });
const guild = { id: G, client: { user: { id: BOT } }, channels: {
  cache: { get: (id) => { const row = state.channels.find((c) => c.id === id); return row && channelView(row); }, values: () => state.channels.map(channelView)[Symbol.iterator]() },
  fetch: async (id) => guarded("fetch", () => { const row = state.threads.find((t) => t.id === id); if (!row) throw new ApiError(404); return threadView(row); }),
  create: async () => { throw new Error("not expected"); },
} };
let deliver;
globalThis.setInterval = (work) => { deliver = work; return { unref() {} }; };
const settle = async () => { for (let i = 0; i < 40; i++) await new Promise((resolve) => setImmediate(resolve)); };

const known = (row) => ({ ...row, ...("last_error" in row ? { last_error: row.last_error !== null } : {}) });
//前の手から変わった行だけを残す (行の頭の列が主キー。消える行は無い)
const seen = new Map();
const changed = (list, rows) => rows.filter((row) => {
  const key = `${list} ${Object.values(row)[0]}`, text = JSON.stringify(row);
  return seen.get(key) !== text && seen.set(key, text);
});
const lists = () => [...TABLES.map((name) => [name, sqlite.prepare(`SELECT * FROM ${name} ORDER BY rowid`).all().map(known)]), ...["channels", "threads", "messages"].map((name) => [name, plain(state[name])])];
const dump = () => ({ changed: Object.fromEntries(lists().map(([name, rows]) => [name, changed(name, rows)]).filter(([, rows]) => rows.length)), saved: state.saved, calls: calls.splice(0) });
const steps = [];
const step = async (at, input, work) => {
  now = clock(at);
  const answer = plain(await work());
  await settle();
  steps.push({ at: now, ...plain(input), answer, ...dump() });
  fail = {};
};
const setPorts = (patch) => { Object.assign(ports, structuredClone(patch)); steps.push({ ports: plain(patch) }); };
const sql = (text) => { sqlite.exec(text); steps.push({ sql: text }); };
const tick = (at) => step(at, { op: "tick" }, async () => { await service.tick(now); });
const send = (at, failing = {}) => step(at, { op: "deliver", fail: failing }, async () => { fail = { ...failing }; deliver(); });

const say = (at, id, content, { edited = false, user = ME, channel = null, thread = null, bot = false, webhook = null, system = false, failing = {} } = {}) => {
  const where = thread ?? channel ?? state.saved;
  const parent = thread ? state.saved : null;
  const input = { op: "message", id, content, edited, user, channel: where, parent, bot, webhook, system, fail: failing };
  return step(at, input, async () => {
    fail = { ...failing };
    const m = { id, content, guildId: G, channelId: where, author: { id: user, bot }, webhookId: webhook, system, channel: thread ? threadView({ id: thread, parent }) : { isThread: () => false }, thread: null,
      reply: async (body) => post("reply", where, body, id),
      startThread: async ({ name }) => guarded("thread", () => { state.threads.push({ id, name, parent: where }); return threadView(state.threads.at(-1)); }) };
    const taken = discord.handlesMessage(m);
    if (taken) await (edited ? discord.messageUpdated(m) : discord.message(m));
    return { taken };
  });
};
const press = (at, custom, { user = ME, guildId = G } = {}) => step(at, { op: "press", custom, user, guild: guildId }, async () => {
  const shown = { text: null, deferred: false };
  const reply = async ({ content }) => { shown.text = content; };
  const i = { isButton: () => true, customId: custom, guildId, channelId: state.saved, user: { id: user, bot: false }, reply, editReply: reply, get deferred() { return shown.deferred; }, deferReply: async () => { shown.deferred = true; } };
  if (discord.handlesInteraction(i)) await discord.interaction(i);
  return shown;
});
const get = (target, headers = {}) => step(new Date(now + 9 * H).toISOString().slice(0, 16), { op: "get", target, headers }, async () => {
  const { status, body } = await callRoute(router, "GET", target, undefined, { headers, guards: true });
  return { status, body: JSON.parse(body) };
});

const POST = "プロジェクト: Cc\nゴール: 出荷する\n受入条件:\n- PR がマージされる\n- Actio task が完了する\n許可: テスト, マージ\ntask: t1";
let discord;
await step("2026-10-10T05:00", { op: "deliver", fail: {} }, async () => {
  discord = await startDailyGoalDiscord({ guild, config: { get: () => state.saved, set: async (_key, value) => { state.saved = value; } }, port: surface, log: { warn: (m) => console.warn(m) } });
  deliver();
});
//受けない投稿
await say("2026-10-10T05:01", "300000000000000001", POST, { channel: "100000000000000070" });
await say("2026-10-10T05:01", "300000000000000002", POST, { bot: true });
await say("2026-10-10T05:01", "300000000000000003", POST, { webhook: "300000000000000099" });
await say("2026-10-10T05:01", "300000000000000004", POST, { system: true });
await say("2026-10-10T05:01", "300000000000000005", "  ");
//書式どおりの登録。同じ投稿がもう一度届いても増えない
await say("2026-10-10T05:30", "300000000000000010", POST);
await say("2026-10-10T05:31", "300000000000000010", POST);
await say("2026-10-10T05:32", "300000000000000010", POST.replace("出荷する", "書き換える"), { edited: true });
await send("2026-10-10T05:33", { send: 500 });
await send("2026-10-10T05:34");
//足りない投稿 → 他人の返信は読まない → 本人の返信 → 編集で登録
await say("2026-10-10T06:00", "300000000000000020", "ゴール: 調べる");
await say("2026-10-10T06:01", "300000000000000021", "受入条件: 報告が出る", { thread: "300000000000000020", user: OTHER });
await say("2026-10-10T06:02", "300000000000000022", "受入条件: 報告が出る", { thread: "300000000000000020" });
await say("2026-10-10T06:03", "300000000000000022", "受入条件: 別", { thread: "300000000000000020", edited: true });
await say("2026-10-10T06:04", "300000000000000020", "ゴール: 調べる\nプロジェクト: なぞ", { edited: true });
await say("2026-10-10T06:05", "300000000000000020", "ゴール: 調べる\nプロジェクト: Concordia\n許可: マージ", { edited: true, user: OTHER });
await say("2026-10-10T06:06", "300000000000000020", "ゴール: 調べる\nプロジェクト: Concordia\n許可: マージ", { edited: true });
//自由な文。AI が使えない → AI が読む (引用の無い条件は捨てる) → そろう
await say("2026-10-10T06:10", "300000000000000030", "Cc の投稿登録を出荷したい。マージもしてよい");
setPorts({ extract: { project: "Cc", goalText: "投稿登録を出荷する", acceptance: ["PR がマージされる"], permissions: { ...none, merge: true, test: true }, actioTaskIds: [], quotes: { project: "Cc", goalText: "投稿登録を出荷したい", "acceptance.0": "PR がマージされる", "permissions.merge": "マージもしてよい" } } });
await say("2026-10-10T06:11", "300000000000000031", "なるほど", { thread: "300000000000000030" });
await say("2026-10-10T06:12", "300000000000000032", "PR がマージされる こと", { thread: "300000000000000030", user: ME });
await say("2026-10-10T06:13", "300000000000000040", "ゴール: 管理職の仕事\nプロジェクト: Cc\n受入条件: 反映\n許可: 反映", { user: BOSS, failing: { thread: 403 } });
await say("2026-10-10T06:14", "300000000000000041", "ゴール: x", { failing: { thread_send: 500 } });
//カードの配達。断られる・応答を失う・見つけ直す
await send("2026-10-10T06:15", { send: 403 });
await send("2026-10-10T06:16");
setPorts({ judge: { raw: { verdict: "behind", reason: "task が動いていない", acceptance: [{ index: 1, outlook: "reached", refs: ["pr:o#1:merged"] }, { index: 2, outlook: "unlikely", refs: [] }] } } });
await tick("2026-10-10T06:29");
await tick("2026-10-10T06:30");
await send("2026-10-10T06:31", { thread_send: 403 });
await send("2026-10-10T06:31");
await send("2026-10-10T06:33", { edit: 500 });
await send("2026-10-10T06:35", { edit: 404 });
await send("2026-10-10T06:36", { fetch: 500 });
await tick("2026-10-10T07:31");
await send("2026-10-10T07:32", { thread_send: "lost" });
await send("2026-10-10T07:33", { recent: 500 });
setPorts({ evidence: evidence([item("pr:o#1:merged", "pr", "PR #1 merged"), item("actio:t1:done", "actio", "Actio task t1 done")], ["revisor"], { t1: "done" }) });
await tick("2026-10-10T08:35");
setPorts({ judge: { error: "判定の実行に失敗しました" } });
await tick("2026-10-10T09:40");
setPorts({ judge: { raw: { verdict: "unknown" } }, evidence: null });
await tick("2026-10-10T10:41");
setPorts({ evidence: evidence([item("pr:o#1:merged", "pr", "PR #1 merged"), item("actio:t1:done", "actio", "Actio task t1 done")]), judge: { raw: { verdict: "stalled", reason: "停滞", acceptance: [] } } });
await tick("2026-10-10T11:42");
await send("2026-10-10T11:43");
setPorts({ judge: { raw: { verdict: "on_track", reason: "そろった", acceptance: [{ index: 1, outlook: "reached", refs: ["pr:o#1:merged"] }, { index: 2, outlook: "reached", refs: ["actio:t1:done"] }] } } });
await tick("2026-10-10T12:43");
await send("2026-10-10T12:44");
//人の停止
await say("2026-10-10T12:50", "300000000000000045", "プロジェクト: Cc\nゴール: もう 1 つ\n受入条件: 終わる");
const rows = () => sqlite.prepare("SELECT id, status FROM daily_goals ORDER BY rowid").all();
const running = rows().find((row) => row.status === "running").id, done = rows().find((row) => row.status === "achieved").id;
await press("2026-10-10T13:00", `dg:stop:${running}`, { user: OTHER });
await press("2026-10-10T13:00", `dg:stop:${done}`);
await press("2026-10-10T13:00", "dg:stop:nope");
await press("2026-10-10T13:00", "dg:candidate:1");
await press("2026-10-10T13:00", `dg:stop:${running}`, { guildId: "100000000000000002" });
await press("2026-10-10T13:01", `dg:stop:${running}`, { user: BOSS });
await press("2026-10-10T13:02", "dg:resend:2026-10-10", { user: BOSS });
for (const target of ["/", "/?date=2026-10-10", "/?date=2026-10-09", "/?date=bad", `/${done}`, "/nope", "/days/2026-10-10", "/days/2026-01-01", "/days/bad"]) await get(target);
for (const name of ["origin", "sec-fetch-site", "forwarded", "x-forwarded-for", "cf-connecting-ip"]) await get("/", { [name]: "x" });
//設定で切ると何もしない
setPorts({ enabled: false });
await get("/");
await say("2026-10-10T14:00", "300000000000000050", POST);
await press("2026-10-10T14:00", `dg:stop:${running}`);
await send("2026-10-10T14:00");
setPorts({ enabled: true });
const by = JSON.stringify({ platform: "discord", userId: ME, guildId: G, channelId: "100000000000000071" }), allowed = JSON.stringify({ ...none, merge: true });
//深夜の投稿は前の業務日。締切が近い。旧方式の行も確認と締切を受ける
await say("2026-10-11T03:40", "300000000000000060", POST);
sql("INSERT INTO daily_goals (id,date,project,repo_path,goal_text,acceptance,actio_task_ids,permissions,confirmed_by,confirmed_at,status,session_id,created_at,updated_at) VALUES ('old','2026-10-10','Concordia','/w/cc','旧方式','[\"PR がマージされる\"]','[]','" + allowed + "','" + by + "',1791579600000,'confirmed','s-old',1791579600000,1)");
sql("INSERT INTO daily_goals (id,date,project,repo_path,goal_text,acceptance,actio_task_ids,permissions,confirmed_by,confirmed_at,status,remaining,stop_reason,created_at,updated_at) VALUES ('older','2026-10-10','Concordia','/w/cc','やり切った','[\"A\"]','[\"t9\"]','" + allowed + "','" + by + "',1791579600000,'exhausted','[{\"item\":\"残り\",\"class\":\"doable\"}]','exhausted',1791579600001,1)");
await tick("2026-10-11T03:59");
setPorts({ journal: "rejected", evidence: evidence([item("pr:o#1:merged", "pr", "PR #1 merged")]) });
await tick("2026-10-11T04:00");
await send("2026-10-11T04:01");
setPorts({ journal: "unknown" });
await tick("2026-10-11T04:02");
await tick("2026-10-11T04:06");
setPorts({ journal: "ok", sections: ["2026-10-10"] });
await tick("2026-10-11T04:12");
await send("2026-10-11T04:13");
await press("2026-10-11T04:20", "dg:resend:2026-10-10");
await press("2026-10-11T04:20", "dg:resend:2026-10-10", { user: BOSS });
//締切を過ぎた下書きへの返信
await say("2026-10-11T05:00", "300000000000000070", "プロジェクト: Cc", { thread: "300000000000000041" });
//9 時の知らせ。応答を失っても 2 通目を出さない
await tick("2026-10-11T08:59");
await tick("2026-10-11T09:00");
await send("2026-10-11T09:01", { send: "lost" });
await send("2026-10-11T09:02");
await send("2026-10-11T09:03");
await tick("2026-10-11T10:00");
//目標なしの日
await say("2026-10-12T08:00", "300000000000000080", "目標なしです。");
await say("2026-10-12T08:01", "300000000000000081", "目標なし");
await tick("2026-10-12T09:00");
await tick("2026-10-13T04:00");
//下書きだけの日。読み切れないうちに締切が来る
await say("2026-10-13T08:00", "300000000000000090", "受入条件: 動く");
sql("UPDATE daily_goal_drafts SET status='open' WHERE id=(SELECT id FROM daily_goal_drafts ORDER BY rowid LIMIT 1)");
await say("2026-10-14T04:00", "300000000000000091", "プロジェクト: Cc", { thread: "300000000000000090" });
await tick("2026-10-14T04:01");
await send("2026-10-14T04:02");
await get("/");

const indexes = sqlite.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND sql IS NOT NULL AND tbl_name LIKE 'daily_goal%' ORDER BY name").all().map((row) => ({ ...row }));
process.stdout.write(`${JSON.stringify({ cases, journal, steps, columns: Object.fromEntries(TABLES.map((name) => [name, tableColumns(sqlite, name)])), indexes })}\n`);
process.exit(0);
