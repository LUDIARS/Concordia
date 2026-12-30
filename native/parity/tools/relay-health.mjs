// P9-16、Discord の配達の点検の期待値を TS 版で書き出す。
//   node --experimental-transform-types --no-warnings native/parity/tools/relay-health.mjs > native/parity/fixtures/relay-health.json
// 動かすのは TS 版そのもの: src/discord/relay-health/*.ts と src/api/relay-health.ts。
// TS 版のセッションの代わりに Discord のチャンネルを 1 つの送り先として渡す (C++ 版は Cc 自身の送信をチャンネルごとに見る)。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { judgeRelayStall } = await load("discord/relay-health/stall-policy.ts");
const { createRelayDropRecorder } = await load("discord/relay-health/drop-recorder.ts");
const { createStallNoticeLedger, formatStallNotice } = await load("discord/relay-health/stall-notice.ts");
const { buildRelayHealthSnapshot } = await load("discord/relay-health/stall-snapshot.ts");
const { createRelayStallMonitor } = await load("discord/relay-health/stall-monitor.ts");
const { relayHealthRouter } = await load("api/relay-health.ts");

// 種を固定した乱数
let seed = 20261224;
const random = (n) => ((seed = (seed * 48271) % 2147483647) >> 8) % n;

const NOW = 1_800_000_000;
const edges = [0, 1, 179, 180, 181, 600, 21599, 21600, 21601];
const judge = [];
const addJudge = (expected, lastDeliveredTs) => judge.push({ nowSec: NOW, expected, lastDeliveredTs, result: judgeRelayStall({ nowSec: NOW, expected, lastDeliveredTs }) });
addJudge([], null);
for (const age of edges) for (const last of [null, NOW - age - 1, NOW - age, NOW - age + 1]) addJudge([{ id: 1, ts: NOW - age, deliveredTs: null }], last);
for (let i = 0; i < 200; ++i) {
  const expected = Array.from({ length: random(6) }, (_, k) => ({ id: k + 1, ts: NOW - (random(3) === 0 ? edges[random(edges.length)] : random(800)), deliveredTs: random(4) === 0 ? NOW - random(100) : null }));
  addJudge(expected, random(3) === 0 ? null : NOW - 300 - random(800));
}

const channels = Array.from({ length: 14 }, (_, i) => `1000000000000000${String(i).padStart(2, "0")}`);
const health = (i, over = {}) => ({ sessionId: `channel:${channels[i]}`, channelId: channels[i], state: "stalled", undelivered: i + 1, oldestUndeliveredId: 1, oldestUndeliveredTs: NOW - i * 61, skippedBeforeDelivery: 0,
  lastDeliveredTs: null, drops: [], likelyReasons: i % 2 ? ["send_failed", "edit_failed"] : ["unknown_no_drop_record"], ...over });
const notices = [[health(0)], [health(3, { oldestUndeliveredTs: null })], [health(1, { oldestUndeliveredTs: NOW + 90 }), health(2)], Array.from({ length: 10 }, (_, i) => health(i)), channels.map((_, i) => health(i))]
  .map((sessions) => ({ sessions, nowSec: NOW, text: formatStallNotice(sessions, NOW) }));

const ledger = createStallNoticeLedger();
const ledgerSteps = [];
for (let i = 0; i < 40; ++i) {
  const stalled = channels.slice(0, 5).filter(() => random(4) !== 0);
  const selected = ledger.select(stalled);
  const posted = random(2) === 0;
  if (posted) ledger.succeeded(selected);
  else ledger.failed(selected);
  ledgerSteps.push({ stalled, selected, posted });
}

// 送信の成否を時の順に流し、口の応答と知らせを取る
let nowMs = NOW * 1000;
const drops = createRelayDropRecorder({ now: () => nowMs });
const rows = new Map();
let nextId = 0;
const log = [];
const repo = {
  listBoundSessions: () => [...rows.keys()].map((id) => ({ sessionId: `channel:${id}`, channelId: id })),
  expectedMessages: (sessionId, since) => rows.get(sessionId.slice(8)).failed.filter((m) => m.ts >= since),
  lastDeliveredTs: (sessionId) => rows.get(sessionId.slice(8)).last,
};
const posts = [];
let postOk = true;
const monitor = createRelayStallMonitor({
  snapshot: (nowSec) => buildRelayHealthSnapshot({ repo, drops, nowSec }),
  post: async (text) => { posts.push(text); return postOk; },
  now: () => nowMs, log: { warn: () => {} },
});
const app = relayHealthRouter({ repo, drops, now: () => nowMs });
const flow = [];
for (let i = 0; i < 160; ++i) {
  nowMs += [500, 20_000, 60_000, 200_000, 1_500_000][random(5)];
  const at = nowMs;
  const pick = random(10);
  if (pick < 6) {
    const channel = channels[random(4)];
    const ok = random(5) === 0;
    const status = ok ? 200 : [0, 400, 403, 500][random(4)];
    const code = status === 400 ? 50035 : status === 403 ? 50001 : null;
    const row = rows.get(channel) ?? { failed: [], last: null };
    rows.delete(channel);
    rows.set(channel, row);
    if (ok) row.last = Math.floor(at / 1000);
    else {
      row.failed.push({ id: ++nextId, ts: Math.floor(at / 1000), deliveredTs: null });
      const detail = status === 0 ? "no_response" : `http=${status}${code ? ` code=${code}` : ""}`;
      const { shouldLog } = drops.record({ sessionId: `channel:${channel}`, reason: "send_failed", path: "webhook-pool", detail });
      if (shouldLog) log.push(`${channel} ${detail}`);
    }
    flow.push({ at, send: { channel, ok, status, code } });
  } else if (pick < 8) {
    flow.push({ at, get: JSON.parse((await callRoute(app, "GET", "/relay-health")).body) });
  } else {
    postOk = random(3) !== 0;
    const before = posts.length;
    const result = await monitor.tick();
    flow.push({ at, tick: { postOk, result, posts: posts.slice(before) } });
  }
}

process.stdout.write(`${JSON.stringify({ judge, notices, ledger: ledgerSteps, flow, log })}\n`);
