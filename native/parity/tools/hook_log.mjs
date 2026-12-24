// フックの記録の画面の口 (計画の決定 71) の期待値を TS 版で書き出す。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/hook_log.mjs > native/parity/fixtures/hook_log.json
// 動かすのは TS 版そのもの: src/api/harness-session.ts の GET /audit と src/db/harness-audit-repo.ts (TS 版の移行を当てた DB の上)。
// events は Nexus が送る形。TS 版の表には、C++ 版が持つ欄だけを入れた行を置く (action・repo・reason は集めないので空)。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { harnessSessionRouter } = await load("api/harness-session.ts");
const { HarnessAuditRepo } = await load("db/harness-audit-repo.ts");

const NOW = Date.parse("2026-12-24T01:30:00.000Z");
const event = (eventId, minutesAgo, more) => ({ eventId, runId: "run-1", hook: "gate", event: "gate", decision: "allow", occurredAt: new Date(NOW - minutesAgo * 60_000).toISOString(), ...more });
const events = [
  event("e-1", 50, { tool: "Bash", projectKey: "Concordia", durationMs: 12 }),
  event("e-2", 40, { event: "block", decision: "deny", tool: "Bash", reasonCode: "no-main-push", projectKey: "Concordia", durationMs: 8 }),
  event("e-3", 40, { decision: "warn", tool: "Edit", reasonCode: "max-repos" }), // 同じ時刻は後から来た方が先
  event("e-4", 30, { hook: "supply", event: "inject" }),
  event("e-5", 20, { runId: "run-2", hook: "intent", event: "start_prompt", decision: "warn", projectKey: "Actio" }),
  event("e-6", 60 * 24 * 20, { runId: "run-2", event: "override", tool: "mcp__docs__write" }),
];
const { db, raw } = await openTsDb(load);
const insert = raw.prepare("INSERT INTO harness_session_audit(id, session_id, project, hook, event, tool, action, repo, rule, decision, reason, detail_json, ms, created_at) VALUES (?, ?, ?, ?, ?, ?, '', '', ?, ?, '', '{}', ?, ?)");
for (const e of events) {
  insert.run(`site-a/${e.eventId}`, e.runId, e.projectKey ?? "", e.hook, e.event, e.tool ?? "", e.reasonCode ?? "", e.decision, e.durationMs ?? 0, Date.parse(e.occurredAt));
}
const router = harnessSessionRouter({ audit: new HarnessAuditRepo(db), rules: {} });
const queries = ["", "?limit=2", "?limit=0", "?limit=-5", "?limit=abc", "?limit=", "?limit=99999", "?decision=deny", "?decision=warn&limit=100", "?decision=nope", "?event=block", "?event=nope&limit=1",
  "?session_id=run-2", "?session_id=", "?session_id=none", "?session_id=run-1&decision=allow&event=inject"];
const calls = [];
for (const query of queries) {
  const { status, body } = await callRoute(router, "GET", `/audit${query}`, undefined);
  calls.push({ query, status, body: JSON.parse(body) });
}
process.stdout.write(`${JSON.stringify({ now: NOW, events, calls }, null, 1)}\n`);
