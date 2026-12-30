// P8 の「空で返す」口の期待値を TS 版で書き出す (計画の決定 58)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/empty_routes.mjs > native/parity/fixtures/empty_routes.json
// 動かすのは TS 版の口そのもの。セッションが 1 つも無く、session-logs の置き場も Io の行き先も無い Cc と同じ状態で呼ぶ。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: process.env.ZOD_DIR ? { zodDir: process.env.ZOD_DIR } : { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { Hono } = await import("hono");

const nothing = { listSessions: async () => [], findSession: async () => null };
const transcriptLogs = { tsSpan: async () => null, countBySession: async () => 0, listBySession: async () => [] };
const deps = { repo: nothing, transcriptLogs, taskStore: () => null };
const sessions = new Hono();
for (const [file, name] of [["lifecycle", "registerLifecycleRoutes"], ["events", "registerEventsRoutes"], ["messages", "registerMessagesRoutes"], ["relay", "registerRelayRoutes"],
  ["skills", "registerSkillRoutes"], ["repo-agents", "registerRepoAgentRoutes"], ["task-links", "registerTaskLinkRoutes"], ["title-goal", "registerTitleGoalRoutes"],
  ["work-phase", "registerWorkPhaseRoutes"], ["human-wait", "registerHumanWaitRoutes"], ["contract", "registerContractRoutes"], ["escalation", "registerEscalationRoutes"],
  ["working-targets", "registerWorkingTargetsRoutes"]]) {
  const module = await load(`api/sessions/${file}.ts`);
  const found = module[name] ?? Object.entries(module).find(([key]) => /^register\w*Routes?$/.test(key))?.[1];
  if (!found) throw new Error(`no register function in ${file}`);
  found(sessions, deps);
}
const { statRouter } = await load("api/stat.ts");
const { sessionLogsRouter } = await load("api/session-logs.ts");
const { agentInstructionsRouter } = await load("api/agent-instructions.ts");
const { ioVoiceRouter } = await load("api/io-voice.ts");
const { IoRelay } = await load("io-voice/relay.ts");

const routers = {
  "/v1/sessions": sessions,
  "/v1/stat": statRouter({ stats: { latestPerSession: async () => [] }, sessions: nothing }),
  "/v1/session-logs": sessionLogsRouter({ resolveWorkspaceRoots: () => [], resolveProjectNames: () => [] }),
  "/v1/instructions": agentInstructionsRouter({ service: { history: async () => [] }, access: { origin: () => "local" } }),
  "/v1/io": ioVoiceRouter({ relay: new IoRelay(null) }),
};
const targets = ["/v1/sessions", "/v1/sessions?limit=5&offset=10", "/v1/sessions?limit=0", "/v1/sessions?limit=9999", "/v1/sessions?limit=abc&offset=-3", "/v1/sessions?limit=&offset=",
  "/v1/sessions?limit=2.7&offset=1.9", "/v1/sessions?status=active", "/v1/sessions/s1", "/v1/sessions/s1/context", "/v1/sessions/s1/tasks", "/v1/sessions/s1/pending-tasks",
  "/v1/sessions/s1/links", "/v1/sessions/s1/messages", "/v1/sessions/s1/messages/unread?client_id=c1", "/v1/sessions/s1/transcript", "/v1/sessions/s1/transcript?tail=1",
  "/v1/sessions/s1/fs/read?path=a", "/v1/sessions/s1/fs/list", "/v1/sessions/s1/fs/grep?q=a", "/v1/sessions/s1/skills", "/v1/sessions/s1/repo-agents", "/v1/sessions/s1/task-links",
  "/v1/sessions/s1/goal", "/v1/sessions/s1/goal-and-go", "/v1/sessions/s1/work-phase", "/v1/sessions/s1/human-wait", "/v1/sessions/s1/contract",
  "/v1/sessions/s1/working-targets", "/v1/sessions/s1/nothing", "/v1/session-logs", "/v1/session-logs?project=a&q=b&limit=5", "/v1/session-logs/2026-12-01.md",
  "/v1/instructions/history", "/v1/instructions/history?agent=dots&status=done&limit=50", "/v1/io/status", "/v1/io/events", "/v1/stat", "/v1/stat/s1"];
const out = [];
for (const target of targets) {
  const [prefix, router] = Object.entries(routers).sort((a, b) => b[0].length - a[0].length).find(([p]) => target === p || target.startsWith(`${p}/`) || target.startsWith(`${p}?`));
  const rest = target.slice(prefix.length);
  const result = await callRoute(router, "GET", rest.startsWith("/") ? rest : `/${rest}`, undefined);
  out.push({ target, status: result.status, body: JSON.parse(result.body) });
}
process.stdout.write(`${JSON.stringify({ routes: out }, null, 1)}\n`);
