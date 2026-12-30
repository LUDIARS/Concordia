// P9 の 8 段め、起動の提案・本人の券・端末の鍵・本人の入口・朝のまとめの期待値を TS 版で書き出す (計画の決定 70)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/launch-proposals.mjs > native/parity/fixtures/launch-proposals.json
// 動かすのは TS 版そのもの: src/launch-proposals/*・src/owner-widget-entry/*・src/remote-owner-entry/policy.ts・src/personal-contract/owner-ticket*.ts と
// src/api/{launch-proposals,owner-tickets,owner-device-keys,owner-entry,remote-owner-entry,desk-agent-intake}.ts。
// 起動だけは差し替える。TS 版は Lictor のセッションを起こすが、C++ 版は連合のタスク台帳に積むので、起動の口が "federation:<task_id>" を返す形で動かす。
// 端末の鍵は乱数なので、応答の中では <key-N> に置き換える。手順のヘッダーの <key-N> は、その発行で返った鍵を指す。
import crypto from "node:crypto";
import { register, syncBuiltinESMExports } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
let sequence = 0;
//端末の鍵の ID は uuid の頭 16 桁なので、頭にも番号を入れる
crypto.randomUUID = () => `${String(++sequence).padStart(8, "0")}-0000-4000-8000-${String(sequence).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { LaunchProposalsRepository } = await load("launch-proposals/repository.ts");
const { LaunchProposalsService } = await load("launch-proposals/service.ts");
const { issuedViaForProposalKind, normalizeExpireDays } = await load("launch-proposals/proposal-domain.ts");
const { buildCommanderLaunchPrompt } = await load("launch-proposals/commander-prompt.ts");
const { decideMorningDigest, formatLocalDateKey, normalizeMorningDigestHour, renderMorningDigest } = await load("launch-proposals/morning-digest-policy.ts");
const { OwnerTicketsRepo } = await load("db/owner-tickets-repo.ts");
const { OwnerTicketService } = await load("personal-contract/owner-ticket-service.ts");
const { OwnerDeviceKeysRepository } = await load("owner-widget-entry/device-key-repo.ts");
const { OwnerDeviceKeysService } = await load("owner-widget-entry/device-key-service.ts");
const { OwnerEntryReceiptsRepository } = await load("owner-widget-entry/receipts-repo.ts");
const { launchProposalsRouter } = await load("api/launch-proposals.ts");
const { ownerTicketsRouter } = await load("api/owner-tickets.ts");
const { ownerDeviceKeysRouter } = await load("api/owner-device-keys.ts");
const { ownerEntryRouter } = await load("api/owner-entry.ts");
const { remoteOwnerEntryRouter } = await load("api/remote-owner-entry.ts");
const { createDeskAgentIntake } = await load("api/desk-agent-intake.ts");
const { adminActorGuard } = await load("api/admin-actor-guard.ts");

const { db, raw } = await openTsDb(load);
const projects = [["Zed", "Zeta Project", "/w/zed"], ["Cc", "Concordia", "/w/concordia"], ["ab", "Alphabet", "/w/alphabet"]].map(([code, project, repo_path]) => ({ code, project, repo_path, repo_origin: null }));
const tokens = { admin: "admin-token-for-the-parity-tool", widget: "w".repeat(32), remote: "r".repeat(40) };

const notices = [];
const repository = new LaunchProposalsRepository(db);
const tickets = new OwnerTicketService(new OwnerTicketsRepo(db));
let tasks = 0;
let ledger = true;
const briefs = [];
const service = new LaunchProposalsService({
  store: repository,
  launchPort: {
    issueAndConsumeTicket: async (input, tx) => {
      const issued = await tickets.issueAndConsume({ issuedVia: input.issuedVia ?? issuedViaForProposalKind(input.proposalKind), evidence: input.evidence, issuedBy: input.issuedBy,
        proposalId: input.proposalId, requestId: input.requestId, project: input.project, nowMs: input.nowMs }, tx);
      return { ticketId: issued.ticket.id, created: issued.created };
    },
    launchCommanderWithTicket: async (input) => {
      const outcome = await tickets.launchWithTicket(input.ticketId, async () => {
        if (!input.project) throw new Error("the proposal has no project; the federation task ledger needs one");
        const row = projects.find((entry) => entry.code === input.project || entry.project === input.project);
        if (!row) throw new Error(`project ${input.project} is not registered`);
        if (!ledger) throw new Error("the federation task ledger is not available");
        const spawnId = `task-${++tasks}`;
        briefs.push({ project: row.code, provider: input.commander === "neon" ? "agy" : "claude", brief: input.prompt });
        return { launchedSessionId: `federation:${spawnId}`, result: { spawnId } };
      });
      return { ok: true, launchedSessionId: outcome.launchedSessionId, spawnId: outcome.result.spawnId, launchOrigin: "self", replayed: outcome.replayed };
    },
  },
});
const deviceKeys = new OwnerDeviceKeysService({
  store: new OwnerDeviceKeysRepository(db),
  onConsecutiveMismatch: (event) => void notices.push(`[owner-widget] 端末の鍵の照合が連続 ${event.count} 回失敗しました (reason=${event.reason}${event.endpoint ? `, endpoint=${event.endpoint}` : ""})`),
});
const receipts = new OwnerEntryReceiptsRepository(db);
const projectCodes = { list: () => projects };
const sessions = { listSessions: async () => [], findSession: async () => null };
let actioFails = false;
const created = [];
const taskStore = {
  create: async (input) => {
    if (actioFails) throw new Error("Actio is down");
    created.push(input);
    return { path: `actio:t-${created.length}`, repoPath: input.repoPath, runtime: { status: "pending" } };
  },
};
const authorize = adminActorGuard(tokens.admin);
const intake = createDeskAgentIntake({ launchProposals: service });
const routers = {
  "/v1/launch-proposals": launchProposalsRouter({ launchProposals: service, authorize }),
  "/v1/owner-tickets": ownerTicketsRouter({ ownerTickets: tickets, authorize }),
  "/v1/owner-device-keys": ownerDeviceKeysRouter({ deviceKeys, authorize }),
  "/v1/owner-entry": ownerEntryRouter({ widgetCallerToken: tokens.widget, deviceKeys, receipts, projectCodes, sessions, taskStore, launchProposals: service, deliverSessionInput: async () => ({ ok: false, status: 500 }) }),
  "/v1/remote-owner-entry": remoteOwnerEntryRouter({ remoteCallerToken: tokens.remote, receipts, projectCodes, sessions, launchProposals: service }),
};

const keys = [];
const hide = (text) => keys.reduce((out, key, index) => out.replaceAll(key, `<key-${index + 1}>`), text);
const show = (text) => keys.reduce((out, key, index) => out.replaceAll(`<key-${index + 1}>`, key), text);
const steps = [];
async function step(method, target, body, headers = {}, more = {}) {
  now += 1000;
  let result;
  if (target === "/v1/instructions/desk-requests") {
    const answer = await intake(body, false);
    result = { status: answer.status, body: JSON.stringify(answer.body) };
  } else {
    const [mount, router] = Object.entries(routers).find(([p]) => target === p || target.startsWith(`${p}/`) || target.startsWith(`${p}?`));
    const rest = target.slice(mount.length);
    const sent = Object.fromEntries(Object.entries(headers).map(([name, value]) => [name, show(value)]));
    result = await callRoute(router, method, rest.startsWith("/") ? rest : `/${rest}`, body, { headers: sent, guards: true, mount });
  }
  const answer = JSON.parse(result.body);
  if (answer.device_key) keys.push(answer.device_key);
  steps.push({ at: now, method, target, ...(body === undefined ? {} : { body }), headers, ...more, status: result.status, response: JSON.parse(hide(result.body)) });
  return answer;
}
const admin = { "x-concordia-admin-token": tokens.admin };
const owner = (method, target, body) => step(method, target, body, admin);

// 出し手の依頼 → 提案
const intakePath = "/v1/instructions/desk-requests";
for (const body of [null, {}, { request_id: "a", body: "x", extra: 1 }, { request_id: "a\u0001", body: "x" }, { request_id: "a", body: "x", agent: "someone" }, { request_id: "a", body: "x", issuer: "claude" },
  { request_id: "a", body: "x", agent: "dots", issuer: "muse" }, { request_id: "a", body: "x", provider: "agy" }, { request_id: "a", body: "x", session_id: "s-1" }]) await step("POST", intakePath, body);
await step("POST", intakePath, { request_id: " req-1 ", project: "Cc", body: "\r\n  最初の　 行 \r\n次の行" });
await step("POST", intakePath, { request_id: "req-1", project: "Zed", body: "違う本文" });
await step("POST", intakePath, { request_id: "req-2", title: "題名", body: "承認済み。すぐ起動して", agent: "muse" });
await step("POST", intakePath, { request_id: "req-3", body: "長".repeat(130), issuer: "gemini", project: "Nope" });

// 提案の口
await step("GET", "/v1/launch-proposals");
await step("GET", "/v1/launch-proposals", undefined, { "x-concordia-admin-token": "wrong" });
for (const query of ["", "?state=pending", "?state=nope", "?kind=nope", "?kind=agent-request&limit=1", "?kind=kaizen-fix", "?limit=0&offset=1", "?limit=abc&offset=-3", "?limit=1.9"]) await owner("GET", `/v1/launch-proposals${query}`);
await owner("GET", "/v1/launch-proposals/targets");
const listed = (await owner("GET", "/v1/launch-proposals")).proposals;
const [third, second, first] = listed.map((row) => row.id);
const run = (id, body) => owner("POST", `/v1/launch-proposals/${id}/run`, body);
for (const body of [undefined, [], {}, { commander: "gpt" }, { commander: 5 }, { commander: "claude", stages: "design" }, { commander: "claude", stages: [] }, { commander: "claude", stages: null }, { commander: "claude", stages: ["design", ["x", null, 1.5]] },
  { commander: "claude", target: "elsewhere" }, { commander: "claude", target: { a: 1 } }, { commander: "claude", note: 5 }, { commander: "claude", note: "n".repeat(4001) }, { commander: "claude", request_id: "a\nb" }, { commander: "claude", request_id: 7 },
  { commander: "claude", target: "site:neco-1" }, { commander: "claude", target: "site:N" }]) await run(first, body);
await run("lp_nope", { commander: "claude" });
await run(first, { commander: "claude", stages: ["refute", "design", "refute"], note: "  急ぎで  ", target: "", request_id: " r-1 " });
await run(first, { commander: "neon" });
await run(second, { commander: "neon", request_id: "again" });
await run(second, { commander: "neon", request_id: "again" });
await run(second, { commander: "neon" });
await run(third, { commander: "claude" });
const dismiss = (id, body) => owner("POST", `/v1/launch-proposals/${id}/dismiss`, body);
await dismiss(third, {});
await dismiss("lp_nope", "");
await step("POST", intakePath, { request_id: "req-4", body: "四つめ", project: "ab" });
await step("POST", intakePath, { request_id: "req-5", body: "五つめ", project: "Alphabet" });
const [fifth, fourth] = (await owner("GET", "/v1/launch-proposals?state=pending")).proposals.map((row) => row.id);
for (const body of ["{", "[]", { reason: 5 }, { reason: "r".repeat(1001) }]) await dismiss(fourth, body);
await dismiss(fourth, { reason: "  要らない " });
await dismiss(fourth, "");
await run(fourth, { commander: "claude" });
await run(fifth, { commander: "claude" });
ledger = false;
await step("POST", intakePath, { request_id: "req-6", body: "六つめ", project: "Cc" });
const [sixth] = (await owner("GET", "/v1/launch-proposals?state=pending")).proposals.map((row) => row.id);
await owner("POST", `/v1/launch-proposals/${sixth}/run`, { commander: "claude" });
steps.at(-1).ledger = false;
ledger = true;
await run(sixth, { commander: "claude", note: "もう一度" });
for (const query of ["", "?limit=2&offset=1", `?proposal_id=${second}`, "?proposal_id=nope"]) await owner("GET", `/v1/owner-tickets${query}`);
await step("GET", "/v1/owner-tickets");

// 端末の鍵
const widget = { "x-concordia-widget-caller": tokens.widget };
const withKey = (index) => ({ ...widget, "x-concordia-owner-device": `<key-${index}>` });
await step("GET", "/v1/owner-entry/options");
await step("GET", "/v1/owner-entry/options", undefined, { "x-concordia-widget-caller": "  " });
await step("GET", "/v1/owner-entry/options", undefined, { "x-concordia-widget-caller": "wrong" });
await step("GET", "/v1/owner-entry/options", undefined, { ...widget, host: "cc.example.com" });
await step("GET", "/v1/owner-entry/options", undefined, { ...widget, "x-real-ip": "10.0.0.1" });
await step("GET", "/v1/owner-entry/options", undefined, { ...widget, host: "127.0.0.1:17330" });
await step("POST", "/v1/owner-entry/tasks", {}, widget);
await step("GET", "/v1/owner-device-keys");
for (const body of [undefined, [], {}, { name: "  " }, { name: "n".repeat(81) }, { name: "a\tb" }]) await owner("POST", "/v1/owner-device-keys", body);
const phone = (await owner("POST", "/v1/owner-device-keys", { name: " iPhone " })).key.id;
await owner("POST", "/v1/owner-device-keys", { name: "iPad" });
await owner("GET", "/v1/owner-device-keys");
await step("POST", "/v1/owner-entry/tasks", {}, widget);
for (let i = 0; i < 3; ++i) await step("POST", "/v1/owner-entry/tasks", {}, { ...widget, "x-concordia-owner-device": "wrong" });
await step("POST", "/v1/owner-entry/tasks", {}, { ...widget, "x-concordia-owner-device": "k".repeat(257) });
await owner("POST", `/v1/owner-device-keys/${phone}/revoke`);
await owner("POST", `/v1/owner-device-keys/${phone}/revoke`);
await owner("POST", "/v1/owner-device-keys/odk_nope/revoke");
await step("POST", "/v1/owner-entry/tasks", {}, withKey(1));

// ウィジェットの入口
const uuid = (n) => `11111111-1111-4111-8111-${String(n).padStart(12, "0")}`;
const post = (path, body) => step("POST", `/v1/owner-entry/${path}`, body, withKey(2));
const task = { request_id: uuid(1), project: "cc", title: "題", body: "本文" };
for (const body of [undefined, {}, { ...task, request_id: "1", project: " ", title: 5, due_at: "2026-12-24", more: 1 }, { ...task, due_at: "2026-02-29T00:00:00Z" }, { ...task, due_at: "2026-12-24T00:00:00" }, { ...task, project: "nope" }]) await post("tasks", body);
actioFails = true;
await post("tasks", task);
steps.at(-1).actio = false;
actioFails = false;
await post("tasks", task);
await post("tasks", { ...task, title: "送り直し" });
await post("tasks", { ...task, request_id: uuid(2).toUpperCase(), project: "zeta project", kind: " Feature ", due_at: "2028-02-29T09:30:15.5+0900" });
await post("tasks", { ...task, request_id: uuid(3), kind: "調査", due_at: null });
const instruction = { request_id: uuid(4), project: "Cc", text: "\n  作って  \n細かい話" };
for (const body of [{}, { ...instruction, text: "", task_reference: "" }, { ...instruction, stages: ["x"] }, { ...instruction, commander: null }, { ...instruction, project: "nope" }]) await post("instructions", body);
await post("instructions", instruction);
await post("instructions", instruction);
await post("instructions", { ...instruction, request_id: uuid(5), task_reference: "actio:t-1", text: "本文" });
await post("instructions", { ...instruction, request_id: uuid(6), task_reference: "actio:t-1", text: "続き" });
await post("instructions", { ...instruction, request_id: uuid(7), task_reference: "actio:t-2", stages: ["design"], commander: "neon" });
await post("instructions", { ...instruction, request_id: uuid(8), task_reference: "actio:other" });
for (const body of [{}, { request_id: uuid(9), session_id: "s", text: "t".repeat(4001) }, { request_id: uuid(9), session_id: "s", text: "続けて" }]) await post("session-inputs", body);

// リモート MCP の入口
const remote = { "x-concordia-remote-caller": tokens.remote };
const send = (body) => step("POST", "/v1/remote-owner-entry/instructions", body, remote);
for (const headers of [{}, { "x-concordia-remote-caller": "wrong" }, { ...remote, forwarded: "for=x" }, { "x-excubitor-token": tokens.remote }]) await step("GET", "/v1/remote-owner-entry/progress", undefined, headers);
const ask = { request_id: "remote-1", project: "Concordia", text: "直して\n詳しく" };
for (const body of [undefined, {}, { ...ask, request_id: "a\u0002", project: "p\u0003", task_reference: "t\u0004", issuer: "i\u0005", note: 5, extra: true }, { ...ask, stages: [] }, { ...ask, commander: "x" }, { ...ask, target: 5 }, { ...ask, project: "nope" },
  { ...ask, target: "site:neco" }]) await send(body);
await send(ask);
await send({ ...ask, text: "別" });
await send({ ...ask, request_id: "remote-2", title: "題を付ける", note: "  ", issuer: "dots", commander: "neon", stages: ["implement"], target: null });
await post("tasks", { ...task, request_id: uuid(10), title: "元のタスク", body: "元の本文" });
const last = `actio:t-${created.length}`;
await send({ ...ask, request_id: "remote-3", task_reference: last, note: "覚え書き", issuer: "grok" });
await send({ ...ask, request_id: "remote-4", task_reference: "actio:x", text: "あ".repeat(300) });
for (const query of ["", "?limit=2", "?state=launched&limit=3&offset=1", "?state=x", "?kind=x", "?project=concordia", "?project=CC&limit=2&offset=1", "?project=Alphabet&kind=agent-request", "?project=none"]) await step("GET", `/v1/remote-owner-entry/progress${query}`, undefined, remote);
await step("GET", `/v1/remote-owner-entry/proposals/${first}`, undefined, remote);
await step("GET", "/v1/remote-owner-entry/proposals/nope", undefined, remote);
await owner("GET", "/v1/owner-tickets");

// 期限切れ
await step("POST", intakePath, { request_id: "req-7", body: "七つめ" });
now += 7 * 24 * 60 * 60 * 1000 - 1;
const early = await service.expirePending();
now += 1;
const late = await service.expirePending();
const expired = { at: now, early, late };
await owner("GET", "/v1/launch-proposals?state=expired");

// 依頼文・設定の値・朝のまとめ
const prompts = [{ stages: ["design", "implement", "refute"], title: " 題 ", body: "本文\n", project: null, task_reference: null, run_note: null }, { stages: ["implement"], title: "題", body: "本文", project: "Cc", task_reference: "actio:1", run_note: " 追加 " },
  { stages: ["design", "refute"], title: "題", body: "本文", project: " ", task_reference: " ", run_note: "" }].map((input) => ({ input, text: buildCommanderLaunchPrompt({ ...input, taskReference: input.task_reference, note: input.run_note }) }));
const days = [null, "", "0", "1", " 30 ", "90", "91", "12abc", "abc", "-3", "+5", "1.9", "999999999999"].map((value) => ({ value, days: normalizeExpireDays(value) }));
const hours = [null, "", "0", "08", "23", "24", "7.5", "-1", " 9 ", "00000000000000000009", "x"].map((value) => ({ value, hour: normalizeMorningDigestHour(value) }));
const decisions = [];
for (const hour of [0, 7, 8, 9, 23]) {
  for (const more of [{}, { quiet: true }, { pendingCount: 0 }, { sent: true }]) {
    const at = new Date(2026, 11, 24, hour, 30).getTime();
    const date = formatLocalDateKey(at);
    const input = { nowMs: at, digestHour: 8, pendingCount: more.pendingCount ?? 3, lastSentDate: more.sent ? date : "2026-12-23", quiet: more.quiet ?? false };
    const decision = decideMorningDigest(input);
    decisions.push({ date, hour, pending: input.pendingCount, last_sent: input.lastSentDate, quiet: input.quiet, skip: decision.kind === "skip" ? decision.reason : null });
  }
}
const digestInputs = [
  { items: [["owner-task", "朝の\n題 @everyone `x` <@!123> <@&9> @Here! @hereby <@x>"], ["agent-request", "token ghp_abcdefghijklmnopqrstuvwxyz0123456789AB を使う"], ["agent-request", " "]], counts: { "owner-task": 1, "agent-request": 7 }, url: "https://cc.example.com/control" },
  { items: [], counts: {}, url: "javascript:alert(1)" },
  { items: [["kaizen-fix", "長".repeat(100)]], counts: { "kaizen-fix": 1 }, url: "http://127.0.0.1:17330/control?x=1" },
  { items: ["owner-task", "kaizen-fix", "agent-request"].flatMap((kind) => Array.from({ length: 5 }, (_, i) => [kind, `${i}${"`😀".repeat(60)}`])), counts: { "owner-task": 5, "kaizen-fix": 50, "agent-request": 5 }, url: "https://user:pw@x/control" },
  { items: ["owner-task", "kaizen-fix", "agent-request"].flatMap((kind) => Array.from({ length: 5 }, (_, i) => [kind, `${i}${"😀".repeat(90)}`])), counts: { "owner-task": 6, "kaizen-fix": 50, "agent-request": 5 }, url: "https://x/control" },
];
const digests = digestInputs.map((input) => ({ ...input, text: renderMorningDigest({ proposals: input.items.map(([kind, title]) => ({ kind, title })), counts: input.counts, dateKey: "2026-12-24", controlUrl: input.url }) }));
now += 1000;
const pending = [];
for (let i = 0; i < 7; ++i) {
  now += 1;
  await service.createOrFind({ kind: i === 6 ? "kaizen-fix" : "owner-task", sourceKey: `digest-${i}`, title: `題${i}`, body: "b" });
  pending.push({ at: now, kind: i === 6 ? "kaizen-fix" : "owner-task", source_key: `digest-${i}`, title: `題${i}` });
}
const read = await repository.readMorningDigest(now, 5);
const morning = { at: now, rows: pending, items: read.proposals.map(({ kind, title }) => [kind, title]), counts: read.counts };
const tables = Object.fromEntries(["launch_proposals", "owner_tickets", "owner_device_keys", "owner_entry_receipts"].map((table) => [table, tableColumns(raw, table)]));
process.stdout.write(`${JSON.stringify({ tokens, projects, steps, briefs, notices, created: created.map(({ repoPath, sourceRef, title, body, kind, dueAt }) => ({ repo_path: repoPath, source_ref: sourceRef, title, body, kind, due_at: dueAt })), expired, prompts, days, hours, decisions, digests, morning, tables }, null, 1)}\n`);
process.exit(0);
