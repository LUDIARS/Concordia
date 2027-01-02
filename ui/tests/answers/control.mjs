// Domain: declarative-ui
// answers/control.json を本物の Cc で確かめる時の見本。書き方は ../answers.mjs の頭。
// Hub のサービスと Excubitor は、この場の小さな HTTP サーバが答える。外のエージェントは、連合の口へつなぐ偽の Nexus が 1 回だけ返事をする。
import { readFileSync, writeFileSync } from "node:fs";
import http from "node:http";
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { free_port } from "../../../native/tests/e2e/cernere.mjs";

const sleep = (ms) => new Promise((done) => setTimeout(done, ms)), iso = (ms) => new Date(ms).toISOString();
const link = await free_port(), outside = await free_port(), HOUR = 3_600_000;

// 外のサービスの偽物。/actio は Hub の答えを返し、/down は答えない
const said = () => {
  const now = Date.now(), at = now - 60_000;
  return {
    "/actio/v1/hub/status": {
      schema: "ludiars.hub-status/v1", service: { code: "actio", name: "Actio", version: "1.4.0" }, observedAt: iso(now), state: "degraded", summary: "期限を過ぎたタスクが 2 件あります",
      metrics: [{ key: "tasks.open", label: "進行中", value: 12, unit: "件" }], attention: [{ id: "late", kind: "human_action", title: "期限を過ぎたタスクを見直す", since: iso(now - HOUR), owner: null }], links: { ui: "https://actio.example.com/" },
    },
    "/api/v1/federation/mesh": {
      generated_at: now, stale_after_ms: 600_000,
      nodes: [{ node: "pc-a", peer_id: null, is_self: true, status: "up", stale: false, scan_completed_at: at }, { node: "pc-b", peer_id: "b", is_self: false, status: "down", stale: false, scan_completed_at: at }],
      coverage: [
        { code: "ac", name: "Actio", project_code: null, nodes: [{ node: "pc-a", covered: true, health: "up", checked_at: at, stale: false }] },
        { code: "me", name: "Memoria", project_code: null, nodes: [{ node: "pc-a", covered: true, health: "down", checked_at: at, stale: false }, { node: "pc-b", covered: true, health: "up", checked_at: at, stale: false }] },
      ],
    },
    "/api/v1/peers": { peers: [{ id: "b", name: "研究室の PC", enabled: true }] },
  };
};
const server = http.createServer((ask, answer) => { const found = said()[ask.url]; answer.writeHead(found ? 200 : 404, { "content-type": "application/json" }); answer.end(JSON.stringify(found ?? {})); });
server.listen(outside, "127.0.0.1");
server.unref();

const sheet = (title, definition) => ({ project: "demo", group: "見本", title, definition });
const ends = [{ id: "done", summary: "終わった", end: "completed" }, { id: "stopped", summary: "やめた", end: "cancelled" }, { id: "late", summary: "期限が切れた", end: "timed_out" }, { id: "failed", summary: "できなかった", end: "failed" }];
const ASK_PERSON = { id: "read", summary: "人が読んで決める", decision: { role: "reviewer", command: "この内容で進めてよい", reason: "人が確かめてから進める", expiresMs: 86_400_000 }, result: { approved: "done", denied: "stopped", expired: "late" } };
const SHORT = { inputs: {}, initial: "read", states: [ASK_PERSON, ...ends.slice(0, 3)], criteria: [] };
const LONG_FOR = (agent) => ({
  inputs: {}, texts: { collect: "変わった所を集める\n新しい順に 3 つ書いてください。" }, outputs: { said: { type: "id", required: true, from: { ref: "reply" } } }, initial: "collect",
  states: [{ id: "collect", summary: "外の人に集めてもらう", ask: "agent-task.request", version: "1.0.0", with: { agent: { const: agent }, task: { text: "collect" } }, result: { answered: "read", failed: "failed", cancelled: "stopped", timed_out: "late" } }, ASK_PERSON, ...ends],
  criteria: [],
});

export const env = {
  CONCORDIA_ADMIN_SETTINGS: "1", CONCORDIA_FEDERATION_LISTEN: "1", CONCORDIA_FEDERATION_LISTEN_PORT: String(link), CONCORDIA_NEXUS_WORK: "1", CONCORDIA_NEXUS_OWNERS: (cc) => `pc-a=${cc.cernere.user_id()}`, CONCORDIA_NEXUS_WORK_ORG_DETAILS: "1",
  CONCORDIA_DESK: "1", CONCORDIA_LAUNCH_PROPOSALS: "1", CONCORDIA_SPRINT_DIALOGUES: "1", CONCORDIA_EXCUBITOR_URL: `http://127.0.0.1:${outside}`,
  CONCORDIA_HUB_CONFIG: (cc) => {
    const path = join(cc.dir, "hub.json");
    writeFileSync(path, JSON.stringify({ intervalMs: 60_000, services: [{ code: "actio", name: "Actio", url: `http://127.0.0.1:${outside}/actio` }, { code: "memoria", name: "Memoria", url: `http://127.0.0.1:${outside}/down` }] }));
    return path;
  },
  CONCORDIA_STATE_MIRROR_DB_PATH: (cc) => join(cc.dir, "mirror.db"),
  CONCORDIA_ANA: "1", CONCORDIA_ANA_TENANT: "ui", CONCORDIA_ANA_DB_PATH: (cc) => join(cc.dir, "ana.db"),
  CONCORDIA_ANA_CONFIG: (cc) => {
    const path = join(cc.dir, "ana.json"), person = cc.cernere.user_id();
    writeFileSync(join(cc.dir, "flow.json"), readFileSync(new URL("../../../native/tests/ana/fixtures/surface-flow-approve.json", import.meta.url)));
    writeFileSync(path, JSON.stringify({
      publicHost: true, roles: [{ person, roles: ["operator", "reviewer", "workflow-editor", "workflow-publisher"], projects: ["demo", "*"] }], flows: ["flow.json"],
      workflows: { projects: ["demo"] }, providers: { agentTasks: { projects: ["demo"], agents: ["dots"], maxPerDay: 6, unattended: true, owner: person } },
    }));
    return path;
  },
};

// 離れた機械から届いた様子の写し。受けた後の表へ、そのまま入れる
function mirror(path, now) {
  const db = new DatabaseSync(path), sha = (one) => one.repeat(40), versions = { reviewPolicyVersion: "p1", testDefinitionVersion: "t1" };
  db.exec("PRAGMA busy_timeout = 5000");
  const stream = db.prepare("INSERT INTO state_mirror_streams (id, environment_id, worker_id, source, generation, epoch, closed_epochs, sequence, phase, part, observed_at, clock_ahead, unreadable, received_at) VALUES (?,?,?,?,1,'e1','[]',1,'current',0,?,0,0,?)");
  const item = db.prepare("INSERT INTO state_mirror_items (stream, subject, revision, body, received_at) VALUES (?,?,?,?,?)");
  const pull = (number, more) => item.run(1, `pr/${number}`, iso(now), JSON.stringify({
    repository: "example/demo", number, title: `見本 ${number}`, status: "open", checkStatus: "test_ok", headSha: sha("a"), baseRef: "main", reviewedHeadSha: sha("a"), attemptId: `job-${number}`, stages: ["tests"],
    tests: [{ name: "unit", status: "passed", durationMs: 1200 }], decision: { state: "needs_human", riskScore: "12", riskThreshold: "15" }, reasonCount: 0, advisoryCount: 0, reviewBasis: { attemptId: `job-${number}`, headSha: sha("a"), ...versions, reusedStages: [] }, basisInForce: { ...versions, decisionPolicyVersion: "d1" }, ...more,
  }), now);
  stream.run(1, "pc-b", "pc-b", "revisor", now, now); stream.run(2, "pc-b", "pc-b", "worker", now, now);
  pull(11, {}); pull(12, { headSha: sha("b") }); pull(13, { tests: [{ name: "unit", status: "failed", durationMs: 900 }, { name: "lint", status: "skipped", durationMs: null }] }); pull(14, { status: "merged", decision: { state: "merged", riskScore: "3", riskThreshold: "15" } });
  item.run(2, "worker/pc-b", iso(now), JSON.stringify({ version: "v1", route: "wss", settingsHash: "s", assignments: 2, keptResults: 1, capabilitiesUntil: iso(now + HOUR) }), now);
  const can = (model, more) => item.run(2, `capability/${model}`, iso(now), JSON.stringify({ provider: "claude", model, version: "2026-12", operations: ["run"], efforts: ["high"], available: true, reason: null, observedAt: iso(now), expiresAt: iso(now + HOUR), settingsVersion: null, ...more }), now);
  can("model-a", {}); can("model-b", { available: false, reason: "usage_limit" });
  db.close();
}

// 偽の Nexus。頼まれた仕事を、言われた件数だけ受け、返事を返す
async function reply(token, count) {
  const frames = [], socket = new WebSocket(`ws://127.0.0.1:${link}/federation/ws`), send = (frame) => socket.send(JSON.stringify({ v: 1, ...frame }));
  socket.addEventListener("message", (event) => frames.push(JSON.parse(event.data)));
  await new Promise((done, fail) => { socket.addEventListener("open", done); socket.addEventListener("error", fail); });
  const take = async (type) => { for (const end = Date.now() + 15_000; Date.now() < end; await sleep(50)) { const at = frames.findIndex((one) => one.type === type); if (at >= 0) return frames.splice(at, 1)[0]; } throw new Error(`${type} が届かない: ${JSON.stringify(frames)}`); };
  send({ type: "hello", site_id: "pc-b", token, site_version: "ui" });
  await take("welcome");
  for (let done = 0; done < count; done += 1) {
  send({ type: "task-claim", request_id: `c-${done}`, capacity: 1, capabilities: { runner_kind: "personal", providers: ["dots"], projects: ["demo"], contracts: ["subscription"], data_class_max: "internal" } });
  let job;
  while (!job) job = (await take("task-assign")).assignments[0];
  send({ type: "task-result", assignment_id: job.assignment_id, outcome: "done", summary: "変わった所は 3 つです。\n1. 画面の見出し\n2. 一覧の並び\n3. 知らせの文" });
  await take("task-result-ack");
  }
  socket.close();
}

const ok = (told, what) => { if (told.status >= 300) throw new Error(`${what}: ${told.status} ${JSON.stringify(told.body)}`); return told.body; };
async function until(what, check) { for (const end = Date.now() + 20_000; Date.now() < end; await sleep(100)) { const found = await check(); if (found) return found; } throw new Error(`時間切れ: ${what}`); }
export const at = {};

export async function seed(cc) {
  const now = Date.now(), db = new DatabaseSync(cc.dbPath), admin = cc.asAdmin();
  db.exec("PRAGMA busy_timeout = 5000");
  // 提案、端末の鍵、依頼の積み直しは、ログインに加えて管理トークンを求める口なので、以後の全部の呼び出しに付ける
  const bare = cc.call.bind(cc);
  at.bare = bare; cc.call = (method, path, body, more = {}) => bare(method, path, body, { ...admin, ...more });
  const put = (table, row) => db.prepare(`INSERT INTO ${table} (${Object.keys(row).join(",")}) VALUES (${Object.keys(row).map(() => "?").join(",")})`).run(...Object.values(row));
  // 拠点と、Nexus の報告
  const site = async (id, name) => ok(await cc.call("POST", "/v1/federation/sites", { site_id: id, name }, admin), id).token;
  const tokens = { a: await site("pc-a", "仕事場の PC"), b: await site("pc-b", "研究室の PC") };
  const nexus = (path, body) => fetch(`http://127.0.0.1:${cc.port}${path}`, { method: "POST", headers: { authorization: `Bearer ${tokens.a}`, "x-concordia-site-id": "pc-a", "content-type": "application/json" }, body: JSON.stringify({ schemaVersion: 1, ...body }) }).then(async (told) => ok({ status: told.status, body: await told.json() }, path));
  const seen = (id, state, project, more = {}) => ({ schemaVersion: 1, eventId: `e-${id}`, source: "nexus", provider: "claude", environment: "pc", nativeSessionId: id, observedAt: iso(now - 120_000), revision: 1, state, ...(project ? { projectKey: project } : {}), ...more });
  await nexus("/v1/nexus/observations", { snapshot: { snapshotId: "s1", complete: true, observedAt: iso(now) }, observations: [
    seen("run-1", "active", "demo", { taskKeys: ["AC-12"], prUrl: "https://github.com/example/demo/pull/3" }), seen("run-2", "waiting", "demo", { provider: "codex" }), seen("run-3", "idle", "tools"), seen("run-4", "unknown", "tools"), seen("run-5", "ended", "demo"),
  ] });
  const work = (id, state, project, title) => ({ workId: id, revision: 1, ...(project ? { projectKey: project } : {}), ...(id === "w4" ? {} : { runId: `run-${id.slice(1)}` }), title, state, startedAt: iso(now - HOUR), updatedAt: iso(now - 300_000) });
  await nexus("/v1/nexus/work", { complete: true, items: [work("w1", "active", "demo", "画面の言い回しを直す"), work("w2", "waiting", "demo", "配色を決めてもらう"), work("w3", "blocked", "tools", "鍵の期限切れを直す"), work("w4", "done", null, "机を片づける")] });
  // プロジェクト、依頼、提案、スプリント
  put("project_codes", { code: "DM", project: "demo", repo_path: "/work/demo", added_by: "test", created_at: now, updated_at: now });
  at.desk = ok(await cc.act("desk.submit", { client_request_id: "first-request", body: "トップの画面を見やすくしてください" }), "依頼").request.id;
  const ask = (id, more) => put("desk_requests", { id, request_key: `web:${id}`, origin: "web", requester: "web", provider: "claude", body: "ログを読みやすくしてください", state: "accepted", created_at: now - HOUR, updated_at: now - HOUR, ...more });
  ask("desk-run", { state: "running", session_id: "run-1", project_code: "DM", task_reference: "actio:AC-12", delivery: "claimed" });
  ask("desk-stuck", { origin: "discord", routing_issue: "launch", project_code: "DM", task_reference: "actio:AC-13", error: "台帳に積めませんでした" });
  ask("desk-failed", { state: "launch_failed", provider: "codex", error: "始められませんでした" });
  const offer = (id, more) => put("launch_proposals", { id, kind: "agent-request", source_key: `k-${id}`, project: "DM", title: `提案 ${id}`, body: "やること\n- 並びを直す\n- 空の時の文を足す", issuer: "duet", state: "pending", created_at: now - HOUR, updated_at: now - HOUR, expires_at: now + 86_400_000, ...more });
  offer("p-1"); offer("p-2", { kind: "owner-task", issuer: null, task_reference: "actio:AC-20" }); offer("p-3", { kind: "kaizen-fix", issuer: null });
  offer("p-4", { state: "launch_failed", launch_error: "登録の無いプロジェクトです", selected_stages_json: '["design","refute"]', selected_commander: "neon", run_note: "急がない" });
  offer("p-5", { state: "dismissed", dismiss_reason: "今はやらない" }); offer("p-6", { state: "launched", launched_session_id: "federation-task:t-1", selected_stages_json: '["design","implement","refute"]', selected_commander: "claude" }); offer("p-7", {});
  const sprint = (id, more) => { const key = `actio:team-1:${id}`; put("sprint_dialogues", { id, dialogue_key: key, projection: JSON.stringify({ version: 1, dialogueKey: key, teamId: "team-1", sprintId: id, sprintName: `スプリント ${id}`, phase: "implementation", revision: 1, sourceFingerprint: "a".repeat(64), held: false, closed: false, reason: "", summary: "画面を 3 つ仕上げる", taskIds: ["t1", "t2"], actioPath: "/tasks/planning", ...more }) }); };
  sprint("12"); sprint("13", { phase: "planning", held: true, taskIds: [] }); sprint("11", { phase: "next_planning", closed: true });
  db.close();
  await until("対象を選ぶカードが出る", async () => { const told = (await cc.read("desk.get", { id: at.desk })).data; return told.request.routing_issue === "project" && told.cards.length; });
  // 端末の鍵
  at.key = ok(await cc.act("device-keys.issue", { name: "電話" }), "鍵").key.id;
  // 運営エンジン
  const made = async (title, definition) => { const one = ok(await cc.call("POST", "/v1/ana/workflows", sheet(title, definition)), title); return { uid: one.workflow.uid, rev: one.version.rev, digest: one.version.digest }; };
  at.short = await made("確かめるだけ", SHORT); at.long = await made("外の人に頼む", LONG_FOR("dots")); at.closed = await made("許していない相手に頼む", LONG_FOR("grok")); at.spare = await made("まだ動かさない", SHORT);
  for (const one of [at.short, at.long, at.closed]) ok(await cc.act("ana.activate", one), "動かせる版");
  const start = async (one, key, title) => ok(await cc.act("ana.start", { project: "demo", flow: one.uid, flowDigest: one.digest, startKey: key, title }), key).run.id;
  at.asked = await start(at.long, "k-1", "今週の変わった所");
  at.said = await start(at.long, "k-7", "返した値の見本");
  await reply(tokens.b, 2);
  at.sent = await start(at.long, "k-8", "返事を待っている見本");
  at.waits = await start(at.short, "k-2", "題を変えてよいか"); at.held = await start(at.short, "k-3", "色を変えてよいか"); at.over = await start(at.short, "k-4", "終わった見本");
  const waiting = async () => (await cc.read("ana.decisions")).data.decisions;
  const asked = await until("判断が 5 つ出る", async () => { const all = await waiting(); return all.length >= 5 && all; });
  at.of = (run) => { const one = asked.find((each) => each.run === run); return { id: one.id, rev: one.rev }; };
  for (const id of [at.over, at.said]) {
    ok(await cc.act("ana.answer", { ...at.of(id), choice: "allow" }), "答える");
    await until("終わる", async () => (await cc.read("ana.run", { id })).data.run.finishedAt);
  }
  await until("頼みを送る", async () => (await cc.read("ana.run", { id: at.sent })).data.kicks.some((one) => one.observation !== "prepared"));
  mirror(join(cc.dir, "mirror.db"), now);
  await until("返事が読める", async () => (at.execution = (await cc.read("ana.run", { id: at.asked })).data.kicks.find((one) => one.replyOf)?.replyOf));
  await until("Hub を読む", async () => (await cc.read("services.hub")).data.services.some((one) => one.display === "degraded"));
  at.loops = await until("ループに出る", async () => { const loop = (await cc.read("loops.list")).data.loops.find((one) => one.items.length); return loop && { workflow: loop.id, key: loop.items[0].key }; });
}
export const reads = {
  "work.list": [{ scope: "mine" }, { scope: "org" }], "desk.get": () => [{ id: at.desk }, { id: "desk-run" }, { id: "desk-stuck" }], "ana.run": () => [{ id: at.asked }, { id: at.waits }, { id: at.over }, { id: at.said }, { id: at.sent }], "ana.reply": () => ({ run: at.asked, execution: at.execution }),
  "ana.workflow": () => [{ uid: at.long.uid }, { uid: at.closed.uid }], "loops.show": () => at.loops,
};
export const acts = [
  ["desk.submit", { client_request_id: "second-request", body: "色を変えてください", provider: "codex" }],
  ["desk.submit", { client_request_id: "second-request", body: "ほかの中身" }, "request_key_reused"],
  ["desk.submit-for", { client_request_id: "third-request", body: "並びを直してください", project: "demo" }],
  ["desk.choose-project", () => ({ id: at.desk, project: "DM" })],
  ["desk.choose-project", () => ({ id: "desk-run", project: "DM" }), "project_selection_unavailable"],
  ["desk.retry", { id: "desk-stuck" }],
  ["desk.retry", { id: "desk-run" }, "launch_retry_unavailable"],
  ["proposals.run", { id: "p-1", stages: ["design", "implement"], commander: "claude", note: "急がない" }],
  ["proposals.run", { id: "none", commander: "claude" }, "launch_proposal_not_found"],
  ["proposals.dismiss", { id: "p-7", reason: "今はやらない" }],
  ["proposals.dismiss", { id: "p-7" }, "launch_proposal_state_conflict"],
  ["device-keys.issue", { name: "時計" }],
  ["device-keys.revoke", () => ({ id: at.key })],
  ["device-keys.revoke", { id: "none" }, "owner_device_key_not_found"],
  ["ana.pause", () => ({ id: at.waits })], ["ana.resume", () => ({ id: at.waits })],
  ["ana.answer", () => ({ ...at.of(at.held), choice: "deny" })],
  ["ana.cancel", () => ({ id: at.waits })],
  ["ana.recheck", () => ({ id: at.sent })],
  ["ana.reauthenticate", { id: "run-none" }, "run_not_found"],
  ["ana.again", () => ({ id: at.over, startKey: "k-5" })],
  ["ana.stop", () => ({ uid: at.short.uid })],
  ["ana.activate", () => at.spare],
  ["ana.start", () => ({ project: "demo", flow: at.spare.uid, flowDigest: at.spare.digest, startKey: "k-6", title: "もう 1 件" })],
];
export const closed = {};
const BOT = "Discord の Bot がつながっていて、知らせを届けそこねた時だけ出る。Bot は本物の Discord が要るので、この試験では動かさない。";
export const unseen = {
  "sessions.progress items[].plan.steps[]": "C++ 版の Cc は予定の中身を受け取らないので、いつも空。",
  "work.repos repos[].worktrees[]": "C++ 版の Cc は PC の作業フォルダを読まないので、いつも空。",
  "services.discord sessions[]": BOT, "services.discord sessions[].drops[]": BOT, "services.discord sessions[].likelyReasons[]": BOT, "services.discord totals[]": BOT,
  "ana.run publication.gaps[]": "変更を公開する工程のフローだけに出る。公開の工程は、本物の Revisor と git の置き場が要る。",
  "ana.run trace[].below[]": "頼んだ先が、さらに別の所へ頼んだ時だけ出る。この試験の相手は 1 段で返す。",
  "ana.flows flows[].projects[].problems[]": "動かせる版にした後で、使う相手の設定を外した時だけ出る。保存と動かせる版の選択は、問題のある版を断る。",
  "ana.workflows workflows[].problems[]": "上と同じ。", "ana.workflow workflow.problems[]": "上と同じ。",
};
