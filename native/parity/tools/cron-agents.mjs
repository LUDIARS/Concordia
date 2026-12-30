// P9 の 17 段め、定時ジョブ (外部エージェントへの指令) の期待値を TS 版で書き出す (計画の決定 71)。
//   ZOD_DIR=<zod の場所> YAML_DIR=<js-yaml の場所> node --experimental-transform-types --no-warnings native/parity/tools/cron-agents.mjs > native/parity/fixtures/cron-agents.json
// 動かすのは TS 版そのもの: src/scheduler/{cron-jobs,agent-dispatch*,agent-jobs/*,agent-job-sources/*}.ts・src/agent-instructions/*.ts・
// src/api/{agent-instructions,cron-job-agent-routes}.ts。DB は node:sqlite の上に TS 版の移行を当てた物。git・Quaestor の答えはここで決めた物を返す。
// croner は入れていないので、予定の時刻は、ここの小さな読み方 (Intl の Asia/Tokyo) で 1 分ずつ見て書く。
import { readFileSync } from "node:fs";
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { register } from "node:module";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
process.env.TZ = "Asia/Tokyo";	// todayIso は機械の時刻を使う。本社の機械と同じにする
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR, yamlDir: process.env.YAML_DIR } });
const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { CRON_JOBS } = await load("scheduler/cron-jobs.ts");
const policy = await load("scheduler/agent-dispatch-policy.ts");
const { createAgentDispatcher } = await load("scheduler/agent-dispatch.ts");
const { createAgentJobRegistry, AGENT_JOB_NAMES } = await load("scheduler/agent-jobs/registry.ts");
const { buildAgentJobResultPost } = await load("scheduler/agent-jobs/result-post.ts");
const { applyKaizenResult } = await load("scheduler/agent-jobs/kaizen-applier.ts");
const { previousKaizenDay } = await load("scheduler/agent-jobs/kaizen-daily.ts");
const { createKaizenFactsReader } = await load("scheduler/agent-job-sources/kaizen-facts.ts");
const { createQuaestorMailSweep } = await load("scheduler/agent-job-sources/quaestor-mail-http.ts");
const { parseServiceMap } = await load("scheduler/agent-job-sources/service-map.ts");
const { parseAiNoteCache } = await load("scheduler/agent-job-sources/ai-note-articles.ts");
const { parseNumstat, readReviewTargets } = await load("scheduler/agent-job-sources/review-targets.ts");
const { normalizeGithubOrigin, readDependencyRepos } = await load("scheduler/agent-job-sources/dependency-repos.ts");
const { toServiceStatusItems } = await load("scheduler/agent-job-sources/service-status-items.ts");
const { canonicalJson } = await load("agent-instructions/instruction-policy.ts");
const { agentLabel, neutralizeLine } = await load("agent-instructions/instruction-posts.ts");
const { InstructionService } = await load("agent-instructions/instruction-service.ts");
const { createInstructionAccessGate } = await load("agent-instructions/public-access.ts");
const { SqliteAgentInstructionStore } = await load("db/agent-instructions-repo.ts");
const { agentInstructionsRouter } = await load("api/agent-instructions.ts");
const { registerCronJobAgentRoutes, serializeCronJobAgent } = await load("api/cron-job-agent-routes.ts");

const iso = (text) => new Date(text);
const seed = readFileSync(new URL("delegation/seed.ts", src), "utf8");
const titleOf = (name) => new RegExp(`call_name: "${name}",[^}]*?title: "([^"]+)"`, "su").exec(seed)[1];
const plain = createAgentJobRegistry({});
const mine = CRON_JOBS.filter((job) => AGENT_JOB_NAMES.includes(job.name));

//予定の時刻
const zone = new Intl.DateTimeFormat("en-US", { timeZone: "Asia/Tokyo", month: "numeric", day: "numeric", hour: "numeric", minute: "numeric", weekday: "short", hourCycle: "h23" });
const days = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
const hit = (field, value) => field === "*" || field.split(",").map(Number).includes(value);
const from = Date.parse("2027-02-20T00:00:00+09:00");
const until = Date.parse("2027-03-20T00:00:00+09:00");
const fires = Object.fromEntries(mine.map((job) => [job.name, []]));
for (let at = from; at < until; at += 60_000) {
  const part = Object.fromEntries(zone.formatToParts(new Date(at)).map(({ type, value }) => [type, value]));
  for (const job of mine) {
    const [minute, hour, day, month, weekday] = job.cron.split(" ");
    if (hit(minute, Number(part.minute)) && hit(hour, Number(part.hour)) && hit(day, Number(part.day)) && hit(month, Number(part.month)) && hit(weekday, days.indexOf(part.weekday))) fires[job.name].push(new Date(at).toISOString());
  }
}

//伏せる・収める・並べる・崩す
const texts = ["a@b.co と x.y+z%w@mail.example.com. です", "@example.com foo@bar x@y.c", "ghp_abcdefgh1234 xghp_abcdefgh github_pat_ABCDEFGH-_1 sk-short sk-longenough1 AKIAABCDEFGH xoxb-12345678",
  "Authorization: Bearer abc.def　次 bearer x BEARER  y Bearer", "https://h/x?token=abc&key=%20z&other=1&Signature=q s ?sig= ?access_token=あい&secret=;x", "https://user:pa:ss@host/x http://user@host HTTPS://a:b@c https://a:@c https://u:p/x@y",
  "Mail:ＡＢ@x.jp,日本a.b@c.d-e.jpn1", "", "plain 日本語 🧪"];
const lines = [["  a\n\tb　c  ", 20], ["@everyone <@1> <#2> <:x:1> <a> <!x <&r>", 200], ["see HTTPS://x.y http://z", 200], ["あいうえお🧪かき", 6], ["", 5], ["12345", 5]];
const agentInputs = [null, "", "  ", "dots", " muse ", "Dots", "claude", 3, ["dots"], "duet", "grok", "gemini"];
const json = [{ b: 1, a: { d: [1, { z: null, y: "x" }], c: true } }, [], null, "s", { "あ": 1, "a": 2, "Z": 3, "10": 4, "9": 5 }];
const fit = [[{ job: "x" }, { a: Array.from({ length: 40 }, (_, i) => `行 ${i}`), b: Array.from({ length: 10 }, (_, i) => ({ i })), c: "残る" }, 300], [{ job: "x" }, { a: [1, 2] }, 8000], [{ job: "x" }, { a: ["y"], c: "z".repeat(400) }, 300]]
  .map(([envelope, data, limit]) => {
    try { return { envelope, data, limit, result: policy.fitParams(envelope, data, limit) }; } catch (error) { return { envelope, data, limit, error: error.message }; }
  });

//ジョブごとの材料
const work = mkdtempSync(join(tmpdir(), "cc-cron-"));
const files = {
  "LUDIARS/service-map.json": JSON.stringify({ repos: [{ name: "alpha", code: "Al", daily_review: true }, { name: "beta", daily_review: true }, { name: "gamma", code: "Ga", daily_review: "yes" }, { name: "../x", code: "X" }, null, { name: "delta", code: "De", daily_review: true }, { name: "eps", code: 3 }] }),
  "fable/ai-note-review/cache.json": JSON.stringify({ articles: [{ title: " 新しい ", last_reviewed: "2026-12-20", universality: "mutable", page_id: "0123456789abcdef0123456789abcdef" }, { title: "古い", section: "A", universality: "mutable", last_reviewed: "2026-11-01", note: " 前回 ", page_id: "01234567-89ab-cdef-0123-456789abcdef" },
    { title: "変わらない", universality: "evergreen" }, { title: "まだ", last_reviewed: "昔", page_id: "zz" }, { title: "境目", last_reviewed: "2026-12-10" }, { title: "" }, null, { title: "境目の次", last_reviewed: "2026-12-11" }] }),
  "Review/alpha/latest.json": JSON.stringify({ head: "a".repeat(40), reviewed_at: "2026-12-14" }), "Review/beta/latest.json": JSON.stringify({ head: "b".repeat(40) }), "Review/delta/latest.json": "{",
  "alpha/package.json": "{}", "alpha/web/package.json": "{}", "alpha/Cargo.toml": "", "beta/package.json": "{}", "gamma/requirements.txt": "", "delta/README.md": "",
};
for (const [path, text] of Object.entries(files)) {
  mkdirSync(dirname(join(work, path)), { recursive: true });
  writeFileSync(join(work, path), text);
}
const git = {
  "alpha rev-parse --verify refs/heads/main": "c".repeat(40), "beta rev-parse --verify refs/heads/main": "b".repeat(40), "delta rev-parse --verify refs/heads/main": "d".repeat(40),
  [`alpha rev-list --count ${"a".repeat(40)}..${"c".repeat(40)}`]: "12",
  [`alpha diff --numstat --no-renames ${"a".repeat(40)}..${"c".repeat(40)}`]: `${Array.from({ length: 33 }, (_, i) => `${i}\t1\tsrc/f${i}.ts`).join("\n")}\r\n-\t-\timg.png\nbad line\n5\t0\twith space.md`,
  "alpha remote get-url origin": "git@github.com:Ludiars/alpha.git", "beta remote get-url origin": "https://github.com/LUDIARS/beta/", "gamma remote get-url origin": "ssh://git@github.com/LUDIARS/gam.ma", "delta remote get-url origin": "https://github.com/other/delta",
  "alpha show main:package.json": JSON.stringify({ dependencies: { "@a/b": "^1.0.0", "bad name": "1", zod: "3.22.0", local: "file:../x", g: "git+ssh://git@h/x", web: "https://u:p@h/x", long: "9".repeat(81), n: 3 }, devDependencies: { vitest: "~2" }, scripts: { x: "y" } }),
  "alpha show main:web/package.json": "not json", "beta show main:package.json": "[]",
};
const readGit = async (path, args) => git[`${path.slice(work.length + 1)} ${args.join(" ")}`] ?? null;
const map = parseServiceMap(JSON.parse(files["LUDIARS/service-map.json"]));
const snapshot = { generatedAt: 0, staleAfterMs: 0, sites: [{ id: "hq", name: "本社", self: true }, { id: "s2", name: "拠点", self: false }], services: [
  { siteId: "hq", code: "zeta", name: "Z", project: null, state: "up" }, { siteId: "s2", code: "Beta", name: "B", project: "P", state: "down" }, { siteId: "hq", code: "alpha", name: "A mail a@b.co", project: "P", state: "down" },
  { siteId: "hq", code: "m", name: "M", project: null, state: "unmonitored" }, { siteId: "hq", code: "u", name: "U", project: null, state: "unknown" }] };
const facts = { failed_runs: [{ call_name: "other", reason: "auth", count: 2 }], failed_cron_jobs: [], human_waiting: 3, instruction_requeues: null, hook_denials: [] };
const sweep = { sweep_status: "failed", failure_kind: "endpoint_unavailable" };
const sources = { services: async () => toServiceStatusItems(snapshot), reviewTargets: () => readReviewTargets({ workspaceRoot: work, repos: map, git: readGit }), aiNoteArticles: async () => parseAiNoteCache(JSON.parse(files["fable/ai-note-review/cache.json"])),
  dependencyRepos: () => readDependencyRepos({ workspaceRoot: work, repos: map, githubOrg: " ludiars ", git: readGit }), lastDoneSummary: async (job) => (job === "deps-sweep-daily" ? null : `前回 ${job}`),
  prepareMailSweep: async () => sweep, kaizenFacts: async (day) => ({ ...facts, days: [day.start.toISOString(), day.end.toISOString()] }), kaizenProjectCodes: () => ["Cc", "Al", "Ge"].sort() };
const instructions = [];
const RealDate = Date;
for (const [name, firedAt] of [["ludiars-status-daily", "2026-12-23T18:00:00.000Z"], ["ludiars-review-weekly", "2026-12-27T19:40:00.000Z"], ["ai-note-biweekly-review", "2026-12-23T21:10:00.000Z"], ["deps-sweep-daily", "2026-12-23T22:10:00.000Z"], ["deps-sweep-daily", "2026-12-24T22:10:00.000Z"],
  ["quaestor-mail-sweep", "2026-12-24T00:40:00.000Z"], ["quaestor-mail-sweep", "2026-12-24T03:40:00.000Z"], ["quaestor-mail-sweep", "2026-12-24T09:40:00.000Z"], ["kaizen-daily", "2026-12-24T00:00:00.000Z"]]) {
  let got;
  const dispatch = createAgentDispatcher({ resolveAgent: () => "dots", jobs: createAgentJobRegistry(sources), instructions: { registerOnce: async (input) => ((got = input), { kind: "registered", id: "x" }) }, templateTitle: titleOf, log: { warn() {} } });
  const at = Date.parse(firedAt);
  globalThis.Date = class extends RealDate { constructor(...args) { super(...(args.length ? args : [at])); } static now() { return at; } };
  const args = CRON_JOBS.find((job) => job.name === name).buildArgs();
  globalThis.Date = RealDate;
  await dispatch({ jobName: name, targetKey: "", args, callName: name, firedAt: iso(firedAt) });
  instructions.push({ name, firedAt, title: got.title, body: got.body, params: got.params });
}

//Quaestor の答え
const mailScenes = [];
const id = "12345678-1234-1234-1234-123456789abc";
const good = { fetched: 3, processed: { invoice: 1, cloud_notice: 0, ci_failure: 1, dependabot: 0, ignore: 1, more: 9 }, committed: 1, needs_review: 1, notified: 0, errors: [{ message_id: "ABC123", error: "mail_rate_limit", text: "secret" }, { message_id: "bad id", error: "x" }, null] };
const crawler = { ready: true, running: false, pending: 2, processed: 5.5, failures: 1, nextAt: 1_800_000_000_000, lastFailure: { stage: "fetch", category: "auth Error", status: 401, at: 1_700_000_000_000 }, backfill: { status: "running", processed: 7, requestId: "r" } };
for (const scene of [
  { name: "口が無い", port: null, replies: [] }, { name: "済み", port: 4000, replies: [[200, good], [200, [{ id }, { id }, { id: "x" }, null]]] }, { name: "要確認が読めない", port: 4000, replies: [[200, good], [500, {}]] }, { name: "要確認が無い", port: 4000, replies: [[200, { ...good, needs_review: 0 }]] },
  { name: "無効", port: 4000, replies: [[200, { ...good, disabled: true }]] }, { name: "形が違う", port: 4000, replies: [[200, { ...good, fetched: -1 }]] }, { name: "断られた", port: 4000, replies: [[403, {}]] }, { name: "サーバーの失敗", port: 4000, replies: [[502, {}]] }, { name: "届かない", port: 4000, replies: [null] },
  { name: "巡回", port: 4000, replies: [[409, { error: "crawler owns ingestion; x" }], [200, crawler], [200, []]] }, { name: "巡回が読めない", port: 4000, replies: [[409, { error: "crawler owns ingestion" }], [200, { ready: 1 }]] }, { name: "別の衝突", port: 4000, replies: [[409, { error: "busy" }]] },
]) {
  const calls = [];
  const replies = [...scene.replies];
  const run = createQuaestorMailSweep({ findService: async () => (scene.port ? { port: scene.port } : null) }, async (url, options) => {
    calls.push(`${options.method ?? "GET"} ${url}`);
    const reply = replies.shift();
    if (!reply) throw new Error("down");
    return { ok: reply[0] >= 200 && reply[0] < 300, status: reply[0], json: async () => reply[1], body: { cancel: async () => {} } };
  });
  mailScenes.push({ ...scene, result: await run(), calls });
}

//結果の文と、提案の登録
const views = [{ title: "題 @here", agent: "dots", status: "done", summary: "まとめ\n2 行", detail: { items: ["a", "", 3, null, { k: "<@1>" }, ...Array.from({ length: 9 }, (_, i) => `項目 ${i}`)] }, instructionId: "inst:dots:x" },
  { title: "t", agent: "muse", status: "failed", summary: "だめ https://x.y", detail: null, instructionId: "i`d" }, { title: "長".repeat(300), agent: "x@y", status: "done", summary: "要".repeat(500), detail: { items: Array.from({ length: 12 }, () => "項".repeat(300)) }, instructionId: "i" },
  { title: "t", agent: "gemini", status: "done", summary: "s", detail: [], instructionId: "i", application: true }].map((view) => ({ view, kind: "報告", post: buildAgentJobResultPost("報告", { jobName: "x", ...view }) }));
const offer = (extra) => ({ title: "直す", reason: "理由 a@b.co", target_repo: "Cc", kind: "cloud_fix", instruction: " 手順 ", ...extra });
const applications = [];
for (const [job, detail, broken] of [
  ["kaizen-daily", { proposals: [offer(), offer(), offer({ target_repo: "Zz" }), offer({ kind: "human_judgment", instruction: undefined, title: "決める" }), offer({ instruction: "" }), offer({ title: "x".repeat(121) }), null, 3, offer({ kind: "other" })], items: ["所見"] }],
  ["kaizen-daily", { proposals: Array.from({ length: 23 }, (_, i) => offer({ title: `案 ${i}` })) }], ["kaizen-daily", { proposals: "x" }], ["kaizen-daily", { proposals: null }], ["kaizen-daily", { items: [] }], ["kaizen-daily", null], ["kaizen-daily", { proposals: [offer()] }, true],
  ["deps-sweep-daily", { proposals: [offer(), offer(), offer({ target_repo: "Al" }), offer({ target_repo: "Ge" })] }],
]) {
  const record = { id: "inst:dots:20261224T000000Z:abcdef", agent: "dots", title: "題", type: "run_task", status: "done", resultSummary: "まとめ", resultDetail: detail, params: { job, data: { repos: [{ code: "Cc" }, { code: "Ge" }, { code: null }, null] } } };
  const proposed = [];
  const cards = [];
  const report = await applyKaizenResult(record, { projects: () => new Map([["Cc", "/cc"], ["Al", "/al"], ["Ge", "/ge"]]), propose: async (input) => { if (broken) throw new Error("db"); proposed.push(input); }, card: async (input) => void cards.push(input) }, () => true, job);
  applications.push({ job, detail, params: record.params, broken: broken ?? false, proposed, cards, report });
}

//DB
const { db, raw } = await openTsDb(load);
let clock = Date.parse("2026-12-24T00:00:00.500Z");
let serial = 0;
const service = new InstructionService({ store: new SqliteAgentInstructionStore(db), now: () => new Date(clock), randomSuffix: () => (++serial).toString(16).padStart(6, "0") });
const router = agentInstructionsRouter({ service, access: createInstructionAccessGate({ publicHost: "cc.example.com", readToken: () => ({ kind: "set", value: "key-1" }) }) });
for (const route of router.routes) if (route.method === "POST") route.handlers.splice(1, 1);	// 本文の長さの middleware (hono) は動かさない
const flow = [];
async function call(method, path, body, { after = 1, headers = {}, type = "application/json" } = {}) {
  clock += after * 1000;
  const sent = { ...headers, ...(body !== undefined && type ? { "content-type": type } : {}) };
  const answer = await callRoute(router, method, path, body, { headers: sent, guards: true });
  flow.push({ method, path, body: body ?? null, raw: typeof body === "string", after, headers: sent, status: answer.status, answer: JSON.parse(answer.body) });
  return flow.at(-1).answer;
}
async function add(agent, params) {
  clock += 1000;
  const made = await service.registerOnce({ agent, type: "run_task", title: `題 ${params.job}`, body: "本文", params, dedupeKey: params.dedupe_key });
  flow.push({ add: { agent, params }, after: 1, made });
  return made.id;
}
const one = await add("dots", { job: "kaizen-daily", dedupe_key: "cron:kaizen-daily:-:2026-12-24T09:00" });
await add("dots", { job: "kaizen-daily", dedupe_key: "cron:kaizen-daily:-:2026-12-24T09:00", other: 1 });
const two = await add("dots", { job: "deps-sweep-daily", dedupe_key: "cron:deps-sweep-daily:-:2026-12-24T07:10" });
const three = await add("muse", { job: "ludiars-status-daily", dedupe_key: "k3" });
for (const query of ["?agent=dots", "?agent=muse&status=pending&limit=1", "", "?agent=", "?agent=claude", "?agent=dots&status=x", "?agent=dots&status=", "?agent=dots&limit=0", "?agent=dots&limit=21", "?agent=dots&limit=1.5", "?agent=dots&limit="]) await call("GET", `/${query}`);
await call("GET", `/${one}`);
await call("GET", "/inst:dots:nope");
for (const body of [{ agent: "muse" }, { agent: "dots", x: 1, y: 2 }, {}, [], "null", "{", { agent: 3 }, { agent: "claude" }, { agent: "dots" }, { agent: "dots" }]) await call("POST", `/${one}/ack`, body);
await call("POST", `/${one}/ack`, { agent: "dots" }, { type: "text/plain" });
await call("POST", "/xx/ack", { agent: "dots" });
const result = (extra) => ({ agent: "dots", status: "done", summary: " 終わり ", detail: { b: 1, a: ["x"] }, ...extra });
for (const body of [result({ status: "ok" }), result({ status: 1 }), result({ summary: "" }), result({ summary: 3 }), result({ summary: undefined }), result({ summary: "字".repeat(401) }), result({ detail: "x" }), result({ detail: null }), result({ detail: [] }), result({ detail: { x: "y".repeat(16000) } }), result({ agent: "muse" }), result({ zz: 1 }),
  result(), result({ detail: { a: ["x"], b: 1 } }), result({ summary: "別" }), result({ status: "failed" })]) await call("POST", `/${one}/result`, body);
await call("POST", `/${one}/ack`, { agent: "dots" });
await call("POST", `/${two}/result`, { agent: "dots", status: "failed", summary: "だめ" });
await call("GET", `/${two}`);
for (const query of ["", "?agent=dots&status=done", "?agent=&status=&limit=", "?limit=101", "?limit=2", "?agent=x", "?status=x"]) await call("GET", `/history${query}`);
await call("GET", "/a/b");
//公開側
for (const headers of [{ "cf-ray": "1" }, { host: "cc.example.com" }, { host: "cc.example.com", "x-excubitor-token": "key-1" }, { host: "cc.example.com", "x-excubitor-token": " key-1 " }, { host: "cc.example.com", authorization: "key-1" }, { host: "cc.example.com", authorization: "Bearer key-1" }, { host: "cc.example.com", "x-excubitor-token": "bad", authorization: "key-1" }]) {
  await call("GET", "/?agent=muse", undefined, { headers });
}
await call("POST", `/${three}/ack`, "{", { headers: { "cf-ray": "1" } });
await call("GET", `/${three}`, undefined, { headers: { "cf-ray": "1", "x-excubitor-token": "key-1" } });
await call("GET", "/history", undefined, { headers: { "cf-ray": "1", "x-excubitor-token": "key-1" } });
await call("POST", `/${three}/ack`, { agent: "muse" }, { headers: { "cf-ray": "1", "x-excubitor-token": "key-1" } });
await call("GET", "/x/y", undefined, { headers: { "cf-ray": "1", "x-excubitor-token": "key-1" } });
const lastSummaries = { "kaizen-daily": await service.lastDoneSummary("kaizen-daily"), "deps-sweep-daily": await service.lastDoneSummary("deps-sweep-daily") };

//カイゼンの集計
const day = previousKaizenDay(iso("2026-12-24T00:00:00.000Z"));
const inside = day.start.getTime();
const factSql = [
  ...[["ludiars-review-weekly", "failed", "Timed out", inside, "cron:ludiars-review-weekly"], ["mystery", "failed", "RATE LIMIT", inside + 1, "cron:kaizen-daily:t1"], ["mystery", "spawn_failed", null, inside + 2, "cron:unknown"], ["mystery", "failed", " ", inside + 3, "x"], ["mystery", "failed", "Unauthorized", day.end.getTime() - 1, null],
    ["mystery", "failed", "boom", day.end.getTime(), "cron:kaizen-daily"], ["mystery", "done", null, inside, "cron:kaizen-daily"]].map(([call, status, error, at, by], index) => ["delegation_runs", { id: `r${index}`, call_name: call, status, error, finished_at: at, triggered_by: by }]),
  ["session_events", { kind: "harness.task_branch.repeated_denial", ts: inside / 1000, payload: "{}" }], ["session_events", { kind: "push_hook_decision", ts: inside / 1000 + 1, payload: '{"allowed":false}' }], ["session_events", { kind: "push_hook_decision", ts: inside / 1000 + 2, payload: '{"allowed":true}' }],
  ["session_events", { kind: "push_hook_decision", ts: day.end.getTime() / 1000, payload: '{"allowed":false}' }],
  ["control_cards", { id: "c1", source_key: "c1", raised_at: inside, closed_at: null, discarded_at: null }], ["control_cards", { id: "c2", source_key: "c2", raised_at: inside, closed_at: day.end.getTime(), discarded_at: null }], ["control_cards", { id: "c3", source_key: "c3", raised_at: inside, closed_at: inside + 1, discarded_at: null }], ["control_cards", { id: "c4", source_key: "c4", raised_at: inside, closed_at: null, discarded_at: inside + 1 }],
  ["agent_instructions", { id: "f1", agent: "dots", type: "run_task", title: "t", body: "b", params: '{"job":"kaizen-daily","dedupe_key":"cron:kaizen-daily:-:x"}', status: "failed", created_at: "x", finished_at: "2026-12-22T15:00:00Z" }],
  ["agent_instructions", { id: "f2", agent: "dots", type: "run_task", title: "t", body: "b", params: '{"job":"kaizen-daily","dedupe_key":"other"}', status: "failed", created_at: "x", finished_at: "2026-12-22T15:00:00Z" }],
  ["agent_instruction_requeue_counts", { jst_date: day.date, count: 4 }],
];
raw.exec("PRAGMA foreign_keys = OFF");
const fill = (table, row) => {
  const info = raw.prepare(`PRAGMA table_info(${table})`).all();
  const full = { ...Object.fromEntries(info.filter((c) => c.notnull && c.dflt_value === null && !c.pk).map((c) => [c.name, /INT/iu.test(c.type) ? 0 : ""])), ...row };
  raw.prepare(`INSERT INTO ${table} (${Object.keys(full).join(",")}) VALUES (${Object.keys(full).map(() => "?").join(",")})`).run(...Object.values(full));
};
raw.exec("PRAGMA ignore_check_constraints = ON");
for (const [table, row] of factSql) fill(table, row);
const readFacts = createKaizenFactsReader(db, CRON_JOBS);
raw.prepare("UPDATE schema_migrations SET applied_at = ? WHERE name = 'cron-agent-job-evidence'").run(day.start.getTime() + 1);
const factsNew = await readFacts(day);
raw.prepare("UPDATE schema_migrations SET applied_at = ? WHERE name = 'cron-agent-job-evidence'").run(day.start.getTime());
const factsOld = await readFacts(day);

//宛先の設定の口
const saved = new Map();
const settings = { getCronJobAgent: (name) => { const parsed = policy.parseAgentChoice(saved.get(name) ?? null); return parsed.ok ? parsed.agent : null; }, setCronJobAgent: async (name, agent) => void (agent === null ? saved.delete(name) : saved.set(name, agent)),
  getCronJobAgentFallbackMinutes: () => Number(saved.get("minutes") ?? 180), setCronJobAgentFallbackMinutes: async (minutes) => {
    if (!Number.isInteger(minutes) || minutes < 1 || minutes > 7 * 24 * 60) throw new Error("fallback_minutes must be an integer between 1 and 10080");
    saved.set("minutes", String(minutes));
  } };
const admin = { routes: [], middleware: [] };
for (const method of ["get", "put"]) admin[method] = (path, handler) => admin.routes.push({ method: method.toUpperCase(), path, handler });
registerCronJobAgentRoutes(admin, { jobs: CRON_JOBS, settings });
admin.get("/v1/admin/cron-jobs", (c) => c.json({ jobs: mine.map((job) => ({ name: job.name, cron: job.cron, default_call_name: job.call_name, call_name: job.call_name, ...serializeCronJobAgent(job, settings) })) }));
const adminFlow = [];
for (const [method, path, body] of [["GET", ""], ["PUT", "/kaizen-daily/agent", { agent: "dots" }], ["PUT", "/kaizen-daily/agent", { agent: " muse " }], ["PUT", "/kaizen-daily/agent", { agent: "claude" }], ["PUT", "/kaizen-daily/agent", { agent: 1 }], ["PUT", "/kaizen-daily/agent", {}], ["PUT", "/kaizen-daily/agent", "x"], ["PUT", "/nope/agent", { agent: "dots" }],
  ["GET", ""], ["PUT", "/kaizen-daily/agent", { agent: null }], ["GET", ""], ["GET", "-agent-fallback"], ["PUT", "-agent-fallback", { minutes: 0 }], ["PUT", "-agent-fallback", { minutes: 1.5 }], ["PUT", "-agent-fallback", { minutes: "9" }], ["PUT", "-agent-fallback", { minutes: 10081 }], ["PUT", "-agent-fallback", { minutes: 60 }], ["GET", "-agent-fallback"]]) {
  const answer = await callRoute(admin, method, `/v1/admin/cron-jobs${path}`, body);
  adminFlow.push({ method, path: `/v1/admin/cron-jobs${path}`, body: body ?? null, raw: typeof body === "string", status: answer.status, answer: JSON.parse(answer.body) });
}

const numstat = "1\t2\ta b\n-\t-\tx\n\n1\t2\t\nq\t1\ty";
const origins = ["https://github.com/LUDIARS/a", " https://github.com/ludiars/a.git/ ", "git@github.com:LUDIARS/a.b", "ssh://git@github.com/LUDIARS/a", "https://u:p@github.com/LUDIARS/a", "https://github.com/LUDIARS/a/b", "https://gitlab.com/LUDIARS/a", "https://github.com/x/a"];
const out = {
  jobs: mine.map((job) => ({ name: job.name, cron: job.cron, kind: plain.get(job.name).resultKind, title: titleOf(job.name), body: plain.get(job.name).body })), allJobs: CRON_JOBS.map((job) => job.name), window: [from, until], fires,
  scrub: texts.map((text) => [text, policy.scrubText(text)]), lines: lines.map(([text, max]) => [text, max, neutralizeLine(text, max)]), labels: ["dots", "duet", "muse", "grok", "gemini", "@x"].map((name) => [name, agentLabel(name)]),
  agents: agentInputs.map((raw) => [raw, policy.parseAgentChoice(raw)]), canonical: json.map((value) => [value, canonicalJson(value)]), fit, files, git, snapshot, facts, sweep, instructions, mailScenes, views, applications,
  flow, start: Date.parse("2026-12-24T00:00:00.500Z"), lastSummaries, factSql, day: { date: day.date, start: day.start.getTime(), end: day.end.getTime() }, factsNew, factsOld, adminFlow,
  numstat: [numstat, parseNumstat(numstat)], origins: origins.map((origin) => { const found = normalizeGithubOrigin(origin); return [origin, found && found.owner.toLowerCase() === "ludiars" ? found.url : null]; }),
  columns: Object.fromEntries(["agent_instructions", "agent_instruction_requeue_counts", "cron_mail_sweeps"].map((table) => [table, tableColumns(raw, table)])),
};
rmSync(work, { recursive: true, force: true });
process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
