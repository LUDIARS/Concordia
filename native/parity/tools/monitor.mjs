// P8 の監視の画面とセッションの一覧の期待値を TS 版で書き出す (計画の決定 57)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/monitor.mjs > native/parity/fixtures/monitor.json
// 動かすのは TS 版そのもの: src/api/monitor.ts・src/api/control-session.ts・src/control-session/session-progress-view.ts・board-projection.ts。
// 観測 → sessions の行の対応だけをここに書き (session_view.cpp と同じ決まり)、形と数え方は TS 版に任せる。
// TS 版が道の中を読んで作る sufficiency と、観測に無い started_at は null に置く (決定 57)。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: process.env.ZOD_DIR ? { zodDir: process.env.ZOD_DIR } : { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { monitorRouter } = await load("api/monitor.ts");
const { controlSessionRouter } = await load("api/control-session.ts");
const { buildSessionProgress } = await load("control-session/session-progress-view.ts");
const { projectBoardEntry } = await load("control-session/board-projection.ts");
const { readSessionWorkPhase } = await load("work/session-work-phase.ts");

const NOW = Date.parse("2026-12-14T10:00:00.000Z");
const minutes = (n) => new Date(NOW - n * 60_000).toISOString();
const observation = (site, id, state, seen, extra = {}) => ({ site, received: minutes(extra.received ?? 1), observation: {
  schemaVersion: 1, eventId: `ev-${id}`, source: "nexus", provider: extra.provider ?? "claude-code", environment: "pc", nativeSessionId: id, observedAt: minutes(seen),
  revision: 1, state, ...(extra.lictor ? { lictor: extra.lictor } : {}), ...(extra.project ? { projectKey: extra.project } : {}), ...(extra.tasks ? { taskKeys: extra.tasks } : {}),
  ...(extra.pr ? { prUrl: extra.pr } : {}) } });

const observations = [
  observation("site-a", "run-1", "active", 1, { project: "Concordia", tasks: ["CC-1", "CC-2"], pr: "https://github.com/LUDIARS/Concordia/pull/1", lictor: "connected" }),
  observation("site-a", "run-2", "waiting", 2, { project: "concordia", provider: "codex" }),
  observation("site-a", "run-3", "idle", 3, { project: "Lapilli" }),
  observation("site-a", "run-4", "active", 4),
  observation("site-a", "run-5", "active", 5),
  observation("site-a", "run-6", "unknown", 6, { project: "Lapilli" }),
  observation("site-a", "run-7", "ended", 7, { project: "Lapilli" }),
  observation("site-a", "run-8", "archived", 8, { project: "Concordia" }),
  observation("site-b", "run-9", "active", 20, { project: "Concordia", received: 20 }),
  observation("site-b", "run-10", "active", 9, { project: "Concordia" }),
];

const seconds = (iso) => Math.floor(Date.parse(iso) / 1000);
const stale = (o) => NOW - Date.parse(o.received) > 15 * 60_000;
const status = (o) => (["ended", "archived"].includes(o.observation.state) ? "ended" : stale(o) || o.observation.state === "unknown" ? "lost" : "active");
const row = (o) => {
  const v = o.observation;
  return { id: v.nativeSessionId, provider: v.provider, repo_path: v.projectKey ?? "", repo_origin: null, target_project: null, branch: null, host: o.site,
    started_at: null, ended_at: null, status: status(o), last_seen_at: seconds(v.observedAt), current_task: null, transcript_path: null, ws_clients: 0, escalation_mode: 0,
    metadata: JSON.stringify({ ...(v.projectKey ? { project: v.projectKey } : {}), source: "nexus", nexus: { site_id: o.site, state: v.state, environment: v.environment,
      lictor: v.lictor ?? "unknown", task_keys: v.taskKeys ?? [], pr_url: v.prUrl ?? null, received_at: o.received, stale: stale(o) } }) };
};
const newest = [...observations].sort((a, b) => Date.parse(b.observation.observedAt) - Date.parse(a.observation.observedAt));
const rows = newest.map(row);
const repo = { listSessions: async ({ status: wanted }) => rows.filter((r) => r.status === wanted), latestEventsByKind: async () => [] };
const roots = ["E:/Document/Ars"];

const monitor = monitorRouter({ repo, resolveWorkspaceRoots: () => roots, metrics: { latest: async () => null, sessionSeries: async () => [] }, now: () => NOW });
const answer = async (router, target, options) => {
  const result = await callRoute(router, "GET", target, undefined, options);
  return { target, status: result.status, body: JSON.parse(result.body) };
};
const routes = [];
const listed = await answer(monitor, "/");
for (const s of listed.body.active) s.sufficiency = null;
// 観測にプロジェクトの無い走行は、TS 版では起きない (repo_path が必ずある)。同じ物を触っているとは言えないので数えない
listed.body.repos = listed.body.repos.filter((r) => r.key !== "");
routes.push(listed);
for (const target of ["/conflicts", "/conflicts?repo=%20", "/conflicts?repo=E:/Document/Ars", "/conflicts?repo=e:%5Cdocument%5Cars%5C&branch=x", "/conflicts?repo=Lapilli",
  "/conflicts?repo=Lapilli&branch=main", "/conflicts?repo=Lapilli&exclude_session=run-3", "/conflicts?repo=nothing", "/metrics", "/metrics/session/run-1",
  "/metrics/session/run%2F1?window_min=30", "/metrics/session/run-1?window_min=0", "/metrics/session/run-1?window_min=99999", "/metrics/session/run-1?window_min=1.5",
  "/metrics/session/run-1?window_min=abc", "/metrics/session/run-1?window_min="]) routes.push(await answer(monitor, target));

const STATUS = { active: ["working", "Nexus の観測: 作業中"], waiting: ["human_wait", "Nexus の観測: 人の判断か結果を待っています"], idle: ["stalled", "Nexus の観測: 動いていません"],
  unknown: [null, "Nexus の観測: 状態が分かりません"] };
const board = newest.filter((o) => status(o) !== "ended").map((o) => {
  const session = row(o);
  const [label, reason] = stale(o) ? [null, "拠点からの報告が 15 分より長く届いていません"] : STATUS[o.observation.state];
  const entry = projectBoardEntry({ session, project: session.repo_path, sideStat: null, lastActivitySec: o.observation.state === "active" ? session.last_seen_at : null,
    nowSec: seconds(o.received) });
  return buildSessionProgress({
    row: { ...entry, digested_fingerprint: null, status: label, status_reason: reason, classified_at: seconds(o.received), nudge_count: 0, nudge_last_at: null,
      unresponsive_reported_at: null, link: null },
    steps: [], desktopPlan: null, workPhase: readSessionWorkPhase({ ...session, metadata: null }), followupFingerprint: null,
    tasks: { state: "ok", items: (o.observation.taskKeys ?? []).map((reference) => ({ reference, status: "", state: "unknown" })) },
  });
}).sort((a, b) => (a.project < b.project ? -1 : a.project > b.project ? 1 : a.session_id < b.session_id ? -1 : 1));
const control = (enabled) => controlSessionRouter({ isEnabled: () => enabled, sessionProgress: async () => board });
const controlled = { on: await answer(control(true), "/sessions"), off: await answer(control(false), "/sessions") };

process.stdout.write(`${JSON.stringify({ now: NOW, workspace_roots: roots, observations, monitor: routes, control: controlled }, null, 1)}\n`);
