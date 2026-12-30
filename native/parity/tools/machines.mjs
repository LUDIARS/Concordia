// 機械の一覧 (計画の決定 68) と費用の画面の口 (計画の §9) の期待値を TS 版で書き出す。
//   TZ=Asia/Tokyo ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/machines.mjs > native/parity/fixtures/machines.json
// 動かすのは TS 版そのもの: src/api/machines.ts と src/db/sessions-repo.ts の listMachines (TS 版の移行を当てた DB の上)、
// src/cost/{org-cost,channel-cost,usage-timeseries,limit-sampler,weekly-quota}.ts。
// 費用は C++ 版で作り方が変わる (Nexus の報告の集計)。ここで照らすのは応答の形と、同じ使用量を渡したときの足し方だけ。
//   - 走行 1 本を TS 版のセッション 1 本に、拠点を子会社に、Cc 自身の AI を本社 (印の無いセッション) に対応させる
//   - 折れ線は累積の差分で足すので、同じ時刻に 0 の行を先に置く (走行の分が全部その時刻の升目に入る)
import { register } from "node:module";

process.env.TZ = "Asia/Tokyo"; // C++ 版は日本時間に固定、TS 版は動く機械の時刻
process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: process.env.ZOD_DIR ? { zodDir: process.env.ZOD_DIR } : { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { machinesRouter } = await load("api/machines.ts");
const { SessionsRepo } = await load("db/sessions-repo.ts");
const { collectOrgCostWindows } = await load("cost/org-cost.ts");
const { collectChannelCostRows } = await load("cost/channel-cost.ts");
const { aggregateUsageTimeseries } = await load("cost/usage-timeseries.ts");
const { aggregateLimitTimeseries } = await load("cost/limit-sampler.ts");
const { latestWeeklyQuotas } = await load("cost/weekly-quota.ts");

const NOW = Date.parse("2026-12-24T01:30:00.000Z"); // 日本時間 12-24 10:30
const seconds = (iso) => Math.floor(Date.parse(iso) / 1000);
const minutes = (n) => new Date(NOW - n * 60_000).toISOString();

// 機械: 走行の状態 → sessions の行は monitor.mjs と同じ決まり
const observation = (site, id, state, seen, received = 1) => ({ site, received: minutes(received), observation: { schemaVersion: 1, eventId: `ev-${id}`, source: "nexus", provider: "claude-code",
  environment: "pc", nativeSessionId: id, observedAt: minutes(seen), revision: 1, state } });
const observations = [
  observation("site-a", "run-1", "active", 3), observation("site-a", "run-2", "waiting", 2), observation("site-a", "run-3", "ended", 9), observation("site-a", "run-4", "unknown", 4),
  observation("site-b", "run-5", "active", 40, 40), observation("site-b", "run-6", "archived", 50, 40),
  observation("site-c", "run-7", "idle", 1), observation("site-c", "run-8", "active", 1),
];
const status = (o) => (["ended", "archived"].includes(o.observation.state) ? "ended" : NOW - Date.parse(o.received) > 15 * 60_000 || o.observation.state === "unknown" ? "lost" : "active");
const { db, raw } = await openTsDb(load);
const insert = raw.prepare("INSERT INTO sessions (id, provider, repo_path, host, started_at, status, last_seen_at) VALUES (?, 'claude-code', 'x', ?, 1, ?, ?)");
for (const o of observations) insert.run(o.observation.nativeSessionId, o.site, status(o), seconds(o.observation.observedAt));
const machines = JSON.parse((await callRoute(machinesRouter({ repo: new SessionsRepo(db) }), "GET", "/", undefined)).body);

// 使用量: 日の境 (日本時間 0 時 = 15:00Z) の両側と、7 日の窓の両側を含む
const run = (site, id, usedAt, input, output, extra = {}) => ({ site, run: { runId: id, revision: 1, provider: extra.provider ?? "claude", contract: extra.contract ?? "subscription",
  outcome: extra.outcome ?? "done", usedAt, inputTokens: input, outputTokens: output } });
const usage = [
  run("site-a", "u-1", "2026-12-23T14:59:59.999Z", 100, 10), // 前の日
  run("site-a", "u-2", "2026-12-23T15:00:00.000Z", 200, 20), // 今日
  run("site-a", "u-3", "2026-12-24T01:25:00.000Z", 1000, 1, { outcome: "running" }),
  run("site-b", "u-4", "2026-12-24T01:29:59.000Z", 5, 5, { provider: "codex", outcome: "running", contract: "org-key" }),
  run("site-b", "u-5", "2026-12-17T15:00:00.000Z", 7, 0), // 7 日の窓の頭
  run("site-b", "u-6", "2026-12-17T14:59:59.000Z", 9000, 0), // 窓の外
  run("site-c", "u-7", "2026-12-20T03:00:00.000Z", 0, 3, { provider: "Codex" }),
  run("site-c", "u-8", "2026-12-24T00:31:00.000Z", 2000, 5, { outcome: "running", provider: "gemini" }),
];
const self = [{ day: "2026-12-24", at: "2026-12-24T00:10:00.000Z", input: 40, output: 2 }, { day: "2026-12-19", at: "2026-12-19T00:10:00.000Z", input: 300, output: 30 }];
const sites = [{ id: "site-a", name: "本社PC" }, { id: "site-b", name: "site-b" }, { id: "site-c", name: "ノート" }];
const tokens = new Map([...usage.map((u) => [u.run.runId, { at: seconds(u.run.usedAt), n: u.run.inputTokens + u.run.outputTokens }]),
  ...self.map((s, i) => [`self-${i}`, { at: seconds(s.at), n: s.input + s.output }])]);
const sessionOf = (id, provider, metadata) => ({ id, provider, repo_path: "", metadata });
const sessions = [...usage.map((u) => sessionOf(u.run.runId, u.run.provider, JSON.stringify({ subsidiary_id: u.site }))), ...self.map((_, i) => sessionOf(`self-${i}`, "ai", null))];
const windows = await collectOrgCostWindows({ listSessionsSeenSince: async () => sessions }, sites, NOW, async (s, wanted) =>
  Object.fromEntries(wanted.map((w) => [w.key, tokens.get(s.id).at >= w.startSec && tokens.get(s.id).at < w.endSec ? tokens.get(s.id).n : 0])));
const running = usage.filter((u) => u.run.outcome === "running").sort((a, b) => Date.parse(b.run.usedAt) - Date.parse(a.run.usedAt)).map((u) => sessionOf(u.run.runId, u.run.provider, null));
const channels = await collectChannelCostRows(running, async () => null, { context: async () => null, cost: async (s) => tokens.get(s.id).n });

const samples = usage.flatMap((u) => {
  const at = seconds(u.run.usedAt);
  const row = (cost) => ({ id: 0, ts: at, session_id: u.run.runId, provider: u.run.provider, subsidiary_id: null, context_tokens: null, cost_tokens: cost });
  return [row(0), row(u.run.inputTokens + u.run.outputTokens)];
});
// TS 版の integerQuery と同じ読み方の結果を [since, bucket] に置く
const nowSec = NOW / 1000;
const series = [["", nowSec - 86400, 600], ["?since=0&bucket=3600", 0, 3600], ["?since=0", 0, 600], ["?since=%20&bucket=0", nowSec - 86400, 600], ["?since=-1&bucket=1.5", nowSec - 86400, 600],
  [`?since=${seconds("2026-12-24T00:31:00Z")}&bucket=86400`, seconds("2026-12-24T00:31:00Z"), 86400], ["?since=99999999999999999999&bucket=abc", nowSec - 86400, 600]]
  .map(([query, since, bucket]) => ({ target: `/v1/cost/timeseries${query}`, body: aggregateUsageTimeseries(samples.filter((s) => s.ts >= since), bucket) }));

process.stdout.write(`${JSON.stringify({ now: NOW, observations, machines, usage, self, sites, overview: { windows, channels }, series,
  limitSeries: aggregateLimitTimeseries([]), quotas: { providers: latestWeeklyQuotas([], null, nowSec) } }, null, 1)}\n`);
