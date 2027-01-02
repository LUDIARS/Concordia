// Domain: declarative-ui
// answers/base.json を本物の Cc で確かめる時の見本。書き方は ../answers.mjs の頭。
// 個人の画面は、許す画面を通る本物のログインでつなぐ。つなぐ側の画面だけが、この場の偽物。
import { createHash, randomBytes, randomUUID } from "node:crypto";
import { DatabaseSync } from "node:sqlite";
import { free_port } from "../../../native/tests/e2e/cernere.mjs";

const RELAY = "https://relay.example", BACK = `${RELAY}/back`, CLAUDE = "https://claude.ai/api/mcp/auth_callback", iso = (ms) => new Date(ms).toISOString();
const sleep = (ms) => new Promise((done) => setTimeout(done, ms));
const ok = (told, what) => { if (told.status >= 400) throw new Error(`${what}: ${told.status} ${JSON.stringify(told.body)}`); return told; };
let front, relay;
export const env = { CONCORDIA_NEXUS_OWNERS: (cc) => `site-1=${cc.cernere.user_id()}`, CONCORDIA_DESK: "1", CONCORDIA_LAUNCH_PROPOSALS: "1", CONCORDIA_SPRINT_DIALOGUES: "1", CONCORDIA_FEDERATION_LISTEN: "1", CONCORDIA_FEDERATION_LISTEN_PORT: String(await free_port()) };

// 許す画面を通って、資格を受ける
async function enter(cc, client, redirect, key) {
  const verifier = randomBytes(48).toString("base64url"), ask = new URLSearchParams({ client_id: client, redirect_uri: redirect, response_type: "code", code_challenge_method: "S256", code_challenge: createHash("sha256").update(verifier).digest("base64url"), state: randomUUID() });
  ok(await cc.call("GET", `/fronts/authorize?${ask}`), "許す画面");
  ask.set("answer", "allow");
  const back = ok(await cc.call("POST", "/fronts/authorize", undefined, { "content-type": "application/x-www-form-urlencoded", form: ask.toString() }), "許す");
  const told = await fetch(`http://127.0.0.1:${cc.frontPort}/oauth/token`, { method: "POST", body: new URLSearchParams({ grant_type: "authorization_code", client_id: client, redirect_uri: redirect, code_verifier: verifier, code: new URL(back.headers.location).searchParams.get("code"), ...(key ? { client_secret: key } : {}) }) });
  return (ok({ status: told.status, body: await told.json() }, "資格").body).access_token;
}
const post = (cc, path, token, body) => fetch(`http://127.0.0.1:${cc.frontPort}${path}`, { method: "POST", headers: { "content-type": "application/json", authorization: `Bearer ${token}` }, body: JSON.stringify(body) }).then(async (told) => ok({ status: told.status, body: await told.json() }, path).body);

// 拠点の報告、起きた事、ループ
async function site(cc, db, now) {
  const token = ok(await cc.call("POST", "/v1/federation/sites", { site_id: "site-1", name: "仕事場の PC" }, cc.asAdmin()), "拠点").body.token;
  const put = db.prepare("INSERT INTO event_feed (event_key,kind,origin,at,exact,site_id,project,subject,detail) VALUES (?1,?2,?3,?4,?5,?6,'demo',?7,?8)");
  [["session.started", "nexus", 1, "run-1", {}], ["session.ended", "nexus", 1, "run-4", {}], ["session.lost", "cloud", 1, "cloud-1", {}], ["pr.merged", "github", 1, "example/demo#3", {}], ["service.stopped", "excubitor", 0, "actio", {}], ["service.unreachable", "hub", 0, "memoria", {}], ["service.recovered", "hub", 0, "actio", {}], ["loop.moved", "loops", 1, "sprint", {}], ["guard.denied", "hooks", 1, "run-1", {}], ["guard.warned", "hooks", 1, "run-2", {}]]
    .forEach(([kind, origin, exact, subject, detail], at) => put.run(`seed-${at}`, kind, origin, now - (at + 1) * 60_000, exact, origin === "nexus" || origin === "hooks" ? "site-1" : null, subject, JSON.stringify(detail)));
  const key = "actio:team-1:12";
  db.prepare("INSERT INTO sprint_dialogues (id,dialogue_key,projection) VALUES ('12',?,?)").run(key, JSON.stringify({ version: 1, dialogueKey: key, teamId: "team-1", sprintId: "12", sprintName: "スプリント 12", phase: "implementation", revision: 1, sourceFingerprint: "a".repeat(64), held: false, closed: false, reason: "", summary: "画面を 3 つ仕上げる", taskIds: ["t1"], actioPath: "/tasks/planning" }));
  const ask = db.prepare("INSERT INTO desk_requests (id,request_key,origin,requester,provider,body,state,created_at,updated_at) VALUES (?1,'web:'||?1,'web','web','claude','ログを読みやすくしてください',?2,?3,?3)");
  ask.run("desk-1", "accepted", now - 3_600_000); ask.run("desk-2", "launch_failed", now - 3_600_000);
  // ループの番人は起動した時と、その後は時々しか読まないので、起動し直して今の行を読ませる。拠点の観測は Cc のメモリにだけあるので、その後で送る
  await cc.stop(); await cc.start();
  const seen = (id, state, more = {}) => ({ schemaVersion: 1, eventId: `e-${id}`, source: "nexus", provider: "claude", environment: "pc", nativeSessionId: id, observedAt: iso(now - 120_000), revision: 1, state, projectKey: "demo", taskKeys: ["AC-12"], ...more });
  const told = await fetch(`http://127.0.0.1:${cc.port}/v1/nexus/observations`, { method: "POST", headers: { authorization: `Bearer ${token}`, "x-concordia-site-id": "site-1", "content-type": "application/json" }, body: JSON.stringify({ schemaVersion: 1, snapshot: { snapshotId: "s1", complete: true, observedAt: iso(now) }, observations: [seen("run-1", "active", { prUrl: "https://github.com/example/demo/pull/3" }), seen("run-2", "waiting", { provider: "codex" }), seen("run-3", "unknown"), seen("run-4", "ended")] }) });
  ok({ status: told.status, body: await told.json() }, "観測");
}

export async function seed(cc) {
  const db = new DatabaseSync(cc.dbPath), now = Date.now();
  db.exec("PRAGMA busy_timeout = 5000");
  await site(cc, db, now);
  const put = db.prepare("INSERT INTO control_cards (id,source_kind,source_key,card_kind,summary,state,raised_at,created_at,updated_at,owner_user_id) VALUES (?1,?2,?1,?6,?3,'open',?4,?4,?4,?5)");
  put.run("mine", "nexus-judgment:site-1", "自分が答えるカード", now, cc.user, "human_judgment");
  put.run("other", "nexus-judgment:site-2", "ほかの人のカード", now, "someone-else", "human_judgment");
  put.run("elsewhere", "e2e", "元の所で片づくカード", now, null, "human_action");
  put.run("triage", "actio-triage:2027-01-01", "閉じてよいタスクが 3 件あります", now, null, "human_judgment");
  // 個人の画面: サーバ側のある画面と、コネクタの道の画面。終わったつなぎも 1 つ残す
  relay = (await cc.act("fronts.register", { name: "サーバ側のある画面", kind: "relay", grants: ["cards:read"], origin: RELAY, redirect: BACK })).body.front.id;
  const art = (await cc.act("fronts.register", { name: "流れを描く画面", kind: "artifact", grants: ["cards:read"] })).body.front.id;
  for (const id of [relay, art]) ok(await cc.act("fronts.approve", { id }), "承認");
  const key = ok(await cc.call("POST", `/v1/admin/fronts/${relay}/key`, {}), "鍵").body.key, through = await enter(cc, relay, BACK, key);
  await post(cc, "/front/v1/connect", through, { contract: "cc-front/1", app: relay, page: "v1" });
  const claude = await enter(cc, "cc-claude", CLAUDE), tool = async (name, input) => JSON.parse((await post(cc, "/mcp", claude, { jsonrpc: "2.0", id: 1, method: "tools/call", params: { name, arguments: input } })).result.content[0].text);
  await tool("front_connect", { contract: "cc-front/1", app: art });
  const gone = (await cc.read("fronts.list")).data.connections.find((one) => one.front === art);
  ok(await cc.act("connections.disconnect", { id: gone.id }), "切る");
  await tool("front_connect", { contract: "cc-front/1", app: art });
  // 下書きは、作る口 (workflows.draft) が開いた時と同じ形で、表へ入れる
  db.prepare("INSERT INTO front_drafts (id,app_id,user_id,body,digest,state,problems,created_at) VALUES ('draft-1',?,?,?,'d1','open',0,?)").run(art, cc.user, JSON.stringify({ title: "朝の確かめ" }), now);
  db.close();
  front = (await cc.act("fronts.register", { name: "朝の画面", kind: "artifact", grants: ["cards:read"] })).body.front.id;
  await sleep(1500);
}
export const reads = { "cards.list": [{ state: "open" }, { state: "all" }] };
export const acts = [
  ["cards.triage", { id: "elsewhere", priority: "high", assignee: "K" }],
  ["cards.triage", { id: "none", priority: "high" }, "not_found"],
  ["cards.answer", { id: "mine", answer: "よい" }],
  ["cards.answer", { id: "other", answer: "よい" }, "owner_only"],
  ["cards.done", { id: "elsewhere" }, "resolve_at_source"],
  ["fronts.register", { name: "止める画面", kind: "relay", grants: ["cards:read"], origin: "https://relay.example", redirect: "https://relay.example/back" }],
  ["fronts.approve", () => ({ id: front })],
  ["fronts.stop", () => ({ id: front })],
  ["connections.disconnect", { id: "none" }, "not_found_or_done"],
  ["drafts.adopt", { id: "none" }, "not_found_or_done"],
  ["drafts.decline", { id: "none" }, "not_found_or_done"],
  ["drafts.decline", { id: "draft-1" }],
  ["fronts.key", () => ({ id: relay })],
];
export const closed = {};
export const unseen = {};
