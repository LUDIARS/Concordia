// Domain: declarative-ui
// answers/review.json を本物の Cc で確かめる時の見本。書き方は ../answers.mjs の頭。
// Actio・Revisor・Excubitor は、この場の偽物 1 つが答える。名前と中身は全部作り物。
import { createHash, randomBytes } from "node:crypto";
import http from "node:http";
import { DatabaseSync } from "node:sqlite";
import { free_port } from "../../../native/tests/e2e/cernere.mjs";

const sha = (text) => createHash("sha256").update(text).digest("hex");
const tasks = [["t-1", "一覧に合計を足す", "open", "設定", "project-1"], ["t-2", "古い画面を片づける", "in_progress", "実装", "project-1"], ["t-3", "読み方を書く", "done", "文書", "project-1"], ["t-4", "支店の一覧を直す", "open", "実装", "project-2"]].map(([id, title, status, kind, projectId]) => ({
  id, title, status, description: "本文", projectId, ownerId: "owner-1", assigneeId: null, teamId: projectId === "project-2" ? "team-2" : null, source: "concordia.taskflow.v3", sourceRef: id, pluginId: "concordia.taskflow.v3", pluginPayload: { kind }, createdAt: "2027-01-01T00:00:00.000Z", updatedAt: "2027-01-01T00:00:00.000Z",
}));
const localPr = (id, number, title, status, checkStatus, more = {}) => ({ id, number, repository: "example/demo", title, author: "作り手", status, checkStatus, draft: false, headRef: `work/${number}`, baseRef: "main", headSha: "a".repeat(40), labels: [], reasons: [], advisories: [], createdAt: "2027-01-01T00:00:00.000Z", updatedAt: "2027-01-01T03:00:00.000Z", ...more });
const locals = [localPr("lp-1", 12, "一覧に合計を足す", "open", "test_ok"), localPr("lp-2", 13, "保存の失敗を直す", "open", "action_required", { draft: true, reasons: ["試験が 1 件落ちた"], humanQuestion: "古い形も残しますか" }), localPr("lp-3", 11, "文言を直す", "merged", "test_ok")];
const fake = http.createServer((ask, answer) => {
  const { pathname, searchParams } = new URL(ask.url, "http://fake"), port = fake.address().port;
  const told = pathname.startsWith("/api/v1/services/") ? { code: pathname.split("/").at(-1), name: "偽物", state: "running", port }
    : pathname === "/v1/local-prs" ? { pullRequests: searchParams.get("state") === "open" ? locals.filter((one) => one.status === "open") : locals }
      : pathname === "/api/tasks" ? { tasks: tasks.filter((one) => one.projectId === searchParams.get("project")), nextCursor: null } : pathname.startsWith("/api/tasks/") ? { task: tasks.find((one) => one.id === pathname.split("/").at(-1)) ?? tasks[0] } : pathname === "/api/auth/me" ? { id: "owner-1", localMode: false } : pathname === "/api/projects/cc" ? { projects: [] } : null;
  answer.writeHead(told ? 200 : 404, { "content-type": "application/json" }).end(JSON.stringify(told ?? { error: "not_found" }));
}).listen(0, "127.0.0.1");
await new Promise((done) => fake.once("listening", done));
fake.unref();
const [listen, ask, socket, gate] = [await free_port(), await free_port(), await free_port(), await free_port()].map(String);

export const env = {
  CONCORDIA_EXCUBITOR_URL: `http://127.0.0.1:${fake.address().port}`,
  CONCORDIA_ACTIO_TASK_BINDINGS: JSON.stringify([["/work/demo", "デモ", "project-1", null], ["/work/branch", "支店の道具", "project-2", "branch-a"]].map(([repoPath, project, projectId, subsidiaryId]) => ({ repoPath, project, projectId, ownerId: "owner-1", tokenEnv: "DEMO_TASK_TOKEN", subsidiaryId, teamId: subsidiaryId && "team-2" }))), DEMO_TASK_TOKEN: randomBytes(16).toString("hex"), CONCORDIA_ACTIO_TRIAGE: "1",
  CONCORDIA_FEDERATION_LISTEN: "1", CONCORDIA_FEDERATION_LISTEN_HOST: "127.0.0.1", CONCORDIA_FEDERATION_LISTEN_PORT: listen,
  CONCORDIA_FEDERATION_ENTRANCE_URL: "https://join.e2e.example", CONCORDIA_FEDERATION_ENTRANCE_PORT: ask, CONCORDIA_FEDERATION_ENTRANCE_WS_PORT: socket,
  CONCORDIA_SESSION_RUNS: "1", CONCORDIA_SESSION_RUN_SECRET: randomBytes(32).toString("hex"), CONCORDIA_SESSION_RUN_EPOCH_PATH: (cc) => `${cc.dir}-epoch/epoch.json`, CONCORDIA_WORKER_GATE_URL: "https://gate.e2e.example", CONCORDIA_WORKER_GATE_PORT: gate,
  CONCORDIA_NEXUS_USAGE: "1", CONCORDIA_DIRECTOR: "1",
};

let admin = false, checks;
const code = {};
const asAdmin = (input) => () => { admin = true; return input; };
const asPerson = (input) => () => { admin = false; return input; };

export async function seed(cc) {
  // 管理トークンは画面の口からは付かない。付けた時の答えの形を見るためだけに、切り替えて足す
  const call = cc.call.bind(cc);
  cc.call = (method, path, body, more = {}) => call(method, path, body, admin ? { ...cc.asAdmin(), ...more } : more);
  for (const [site_id, name] of [["demo-pc", "デモの PC"], ["old-pc", "古い PC"], ["spare-pc", null]]) await call("POST", "/v1/federation/sites", { site_id, name }, cc.asAdmin());
  await call("POST", "/v1/federation/sites/old-pc/revoke", undefined, cc.asAdmin());
  await call("POST", "/v1/admin/worker-tokens", { worker: "concordia_worker_demo", sites: ["demo-pc"], days: 30, thinking: true, reviews: true, loopSite: "demo-pc" });
  for (const [name, asked] of [["yes", { action: "issue", worker: "concordia_worker_spare", sites: ["spare-pc"], days: 7, thinking: true, loopSite: "spare-pc" }], ["no", { action: "revoke", worker: "concordia_worker_demo" }], ["shown", { action: "rotate", worker: "concordia_worker_demo", days: 30 }]]) code[name] = (await call("POST", "/v1/admin/worker-tokens/requests", asked, cc.asAdmin())).body.code;

  const db = new DatabaseSync(cc.dbPath), now = Date.now(), sec = Math.floor(now / 1000), hour = 3_600_000;
  db.exec("PRAGMA busy_timeout = 5000");
  const add = (table, rows) => rows.forEach((row) => db.prepare(`INSERT INTO ${table} (${Object.keys(row).join(",")}) VALUES (${Object.keys(row).map(() => "?").join(",")})`).run(...Object.values(row)));
  const pr = (number, title, more) => ({ repo_origin: "example/demo", number, title, url: `https://github.com/example/demo/pull/${number}`, head_branch: `work/${number}`, base_branch: "main", state: "open", ci_status: "success", review_state: "needs_review", created_at: sec - 7200, updated_at: sec - 600, ...more });
  add("pr_records", [pr(1, "一覧に合計を足す", { review_state: "approved" }), pr(2, "保存の失敗を直す", { ci_status: "failure", review_state: "changes_requested", author_session_id: "s-1" }), pr(3, "読み方を書く", { ci_status: "pending" }), pr(4, "文言を直す", { state: "merged", review_state: "approved", merged_at: sec - 3600 }), pr(5, "", { ci_status: "unknown", review_state: "none", url: null })]);

  add("actio_triage_days", [{ date: "2027-01-01", started: now - hour, report: JSON.stringify({ date: "2027-01-01", projects: [], discoveryFailed: false, proposalCount: 0 }), delivery: "none" }]);
  add("actio_checksheet_days", [{ day: "2027-01-01", discovery_failed: 0 }]);
  add("actio_checksheet_projects", [{ day: "2027-01-01", name: "デモ", binding_key: "none", error: null }, { day: "2027-01-01", name: "読めない所", binding_key: "none", error: "timeout" }]);
  checks = db.prepare("SELECT id FROM actio_checksheet_projects WHERE name='デモ'").get().id;
  add("actio_checksheet_items", ["t-1", "t-2", "t-3", "t-4", "t-5"].map((id, i) => ({ project: checks, task_id: id, revision: sha(id), title: `確かめる事 ${i + 1}`, prs: JSON.stringify(i ? [] : ["https://github.com/example/demo/pull/4", "ほかの所の PR"]) })));
  add("actio_checksheet_decisions", [{ id: "d-3", task_id: "t-3", revision: sha("t-3"), project: checks, action: "confirmed", note: "", actor: "web:org:someone", at: now - hour, outcome: "done" }, { id: "d-4", task_id: "t-4", revision: sha("t-4"), project: checks, action: "problem", note: "数が合わない", actor: "local-admin", at: now - hour, outcome: "unknown" }]);

  const at = { created_at: now - 5 * hour, updated_at: now - hour };
  add("director_cases", [{ id: "case-1", title: "合計を見えるようにする", goal: "一覧を開くと、合計がすぐ分かる。", project: "デモ", ...at }, { id: "case-2", title: "まだ始めていない目標", goal: "決めてから始める。", project: "別の所", ...at }]);
  const step = (sequence, kind, title, status, more = {}) => ({ id: `step-${sequence}`, case_id: "case-1", sequence, kind, title, status, ...at, ...more });
  add("director_steps", [step(1, "plan", "設計を書く", "completed"), step(2, "implement", "合計を出す", "blocked", { handoff_note: "delegation run run-1 failed", delegation_run_id: "run-1", task_path: "actio:t-1" }), step(3, "review", "審査に出す", "blocked", { local_pr_id: "lp-1" }), step(4, "complete", "終わりを確かめる", "pending"), { ...step(1, "plan", "設計を書く", "pending"), id: "step-9", case_id: "case-2" }]);
  const ask = (id, more) => ({ id, case_id: "case-1", step_id: "step-3", kind: "scope", question: "古い形も残しますか", facts_json: JSON.stringify(["古い形を使う所が 2 つある"]), options_json: JSON.stringify(["残す", "やめる"]), impact: "残すと、直す所が増える", decision: "ask_human", instruction: "どちらかを選んでください。", genius_available: 0, genius_cards_json: "[]", created_at: now - hour, ...more });
  add("director_decisions", [ask("dec-1", {}), ask("dec-2", { step_id: "step-1", kind: "design", question: "plan v1", facts_json: JSON.stringify(["# 設計\n\n- 合計を出す"]), plan_version: 1, human_answer: "approve", human_answered_at: now - 2 * hour })]);

  const used = (run_id, provider, hours, input_tokens, more = {}) => ({ site_id: "demo-pc", source: "nexus", run_id, revision: 1, project_key: "demo", provider, contract: "subscription", outcome: "succeeded", started_at: now - hours * hour, used_at: now - hours * hour, input_tokens, output_tokens: 200, received_at: now, ...more });
  add("nexus_run_usage", [used("run-a", "claude-code", 0, 1200, { outcome: "running" }), used("run-b", "codex-cli", 2, 5400), used("run-c", "claude-code", 4, 3000)]);
  add("nexus_usage_reports", [{ site_id: "demo-pc", last_report_at: now }]);

  const join = (id, siteId, state, more = {}) => ({ id, site_id: siteId, name: `${siteId} の Nexus`, platform: "linux", version: "1.2.3", scope: "connect", code: "ABCD-2345", poll_challenge: `p-${id}`, claim_challenge: `c-${id}`, state, created_at: now - 60_000, expires_at: now + 600_000, ...more });
  const decided = { decided_by: cc.user, decided_at: now - 50_000 };
  add("federation_joins", [join("join-1", "cloud-a", "pending"), join("join-2", "cloud-b", "pending", { platform: "", version: "" }), join("join-3", "demo-pc", "pending"), join("join-4", "cloud-c", "approved", decided), join("join-5", "cloud-d", "claimed", { ...decided, claimed_at: now - 40_000, connected_at: now - 30_000 }), join("join-6", "cloud-e", "denied", { ...decided, ended_by: cc.user, ended_at: now - 20_000 }), join("join-7", "cloud-d", "pending")]);

  const run = (id, state, more = {}) => ({ request_id: id, idempotency_key: id, attempt_id: `a-${id}`, epoch: "e1-0000000000000000", request_hash: sha(id), workflow_id: "demo-report", workflow_version: "1", service: "demo", operation: "report", profile: "default", target: "cloud", kind: "one-shot", state, key_state: "closed", launch_by: now, report_sequence: 0, cancel_requested: 0, restored: 0, created_at: now - hour, updated_at: now, ...more });
  const place = JSON.stringify({ repository: "example/demo", ref: "results/1", commit: "b".repeat(40), files: { ref: "results/1-files", commit: "c".repeat(40), count: 2 } });
  add("session_run_requests", [run("req-1", "succeeded", { finished_at: now, evidence: place }), run("req-2", "failed", { finished_at: now, reason: "launch_timeout", evidence: JSON.stringify({ repository: "example/demo", ref: "results/2", commit: "d".repeat(40) }) }), run("req-3", "succeeded", { finished_at: now }), run("req-4", "succeeded", { finished_at: now }), run("req-5", "denied", { reason: "workflow_disabled" })]);
  add("session_run_answers", [{ request_id: "req-1", bytes: 90_000, cut: 1, text: "# 答え\n合計は 3 件でした。\n<b>太字にはならない</b>" }, { request_id: "req-3", bytes: 10, cut: 0, text: null, problem: "not_text" }, { request_id: "req-4", bytes: 10, cut: 0, text: null }]);

  const issue = (issue_number, issue_title, status, more = {}) => ({ id: `issue-${issue_number}`, repo_origin: "example/demo", issue_number, issue_title, issue_url: `https://github.com/example/demo/issues/${issue_number}`, label: "Cc", actor: "labeler", issue_author: "writer", project_code: "DM", repo_path: "/work/demo", branch: `issue/${issue_number}`, status, created_at: now - hour, updated_at: now, ...more });
  add("github_issue_runs", [issue(21, "合計が出ない", "awaiting_approval"), issue(22, "文言の誤り", "published", { github_pr_url: "https://github.com/example/demo/pull/9" }), issue(23, "開けない", "failed", { detail: "直す所が見つからなかった" }), issue(24, "遅い", "running")]);

  add("front_apps", [{ id: "front-1", name: "朝の画面", kind: "artifact", owner_user_id: "someone", shared: 0, origin: "", redirect: "", grants: JSON.stringify(["cards:read"]), state: "approved", created_at: now }]);
  add("front_passes", [{ id: "pass-1", user_id: "someone", client: "front-1", access_sha256: "x1", access_expires_at: now + hour, refresh_sha256: "y1", created_at: now, expires_at: now + 24 * hour, last_used_at: now }]);
  add("front_connections", [{ id: "conn-1", app_id: "front-1", user_id: "someone", pass_id: "pass-1", session_sha256: "s1", page: "2 版", connected_at: now - hour, last_seen_at: now }, { id: "conn-2", app_id: "front-1", user_id: "someone", pass_id: "pass-1", session_sha256: "s2", page: "1 版", connected_at: now - 3 * hour, last_seen_at: now - 2 * hour, ended_at: now - 2 * hour, end_reason: "idle", ended_by: "" }]);
  add("front_drafts", [{ id: "draft-1", app_id: "front-1", user_id: "someone", body: JSON.stringify({ title: "朝の片づけ", project: "DM" }), digest: "z1", state: "adopted", problems: 0, created_at: now - hour, decided_by: cc.user, decided_at: now, uid: "wf_demo", rev: 3 }, { id: "draft-2", app_id: "front-1", user_id: "someone", body: JSON.stringify({ title: "やめた物" }), digest: "z2", state: "declined", problems: 1, created_at: now - hour, decided_by: cc.user, decided_at: now }]);
  db.close();
}

export const reads = {
  "checksheet.get": [{}, { date: "2027-01-01" }],
  "checksheet.items": () => ({ date: "2027-01-01", project: String(checks), page: "0" }),
  "usage.timeseries": [{}, { bucket: 3600 }],
  "cases.get": [{ id: "case-1" }, { id: "case-2" }],
  "session-runs.answer": { id: "req-1" },
  "worker-tokens.request": () => [{ code: code.shown }, { code: code.yes }],
  "issues.list": [{ limit: 20 }, { status: "awaiting_approval" }],
};
const select = (id, action, note) => ({ date: "2027-01-01", project: String(checks), selections: [{ taskId: id, revision: sha(id), action, note }] });
export const acts = [
  ["checksheet.submit", () => select("t-1", "confirmed", "")],
  ["checksheet.submit", () => select("t-2", "problem", "数が合わない")],
  ["federation.add-site", asPerson({ site_id: "new-pc", name: "新しい PC" }), "admin_token_required"],
  ["federation.add-site", asAdmin({ site_id: "new-pc", name: "新しい PC" })],
  ["federation.add-site", asAdmin({ site_id: "new-pc" }), "site_exists"],
  ["federation.revoke-site", asAdmin({ site_id: "new-pc" })],
  ["federation.revoke-site", asAdmin({ site_id: "new-pc" }), "site_not_found_or_already_revoked"],
  ["issues.approve", asPerson({ id: "issue-21" }), "admin_token_required"],
  ["issues.approve", asAdmin({ id: "issue-21" }), "github_issue_runs_disabled"],
  ["issues.reject", asPerson({ id: "issue-21", reason: "今はしない" }), "admin_token_required"],
  ["issues.retry", asPerson({ id: "issue-23" }), "admin_token_required"],
  ["joins.approve", { id: "join-1", code: "AAAA-AAAA" }, "wrong_code"],
  ["joins.approve", { id: "join-1", code: "abcd 2345" }],
  ["joins.approve", { id: "join-3", code: "ABCD-2345" }, "site_taken"],
  ["joins.deny", { id: "join-2" }],
  ["joins.deny", { id: "join-2" }, "not_found_or_done"],
  ["joins.revoke", { id: "join-5" }],
  ["session-runs.issue-worker-token", { worker: "concordia_worker_demo", sites: ["demo-pc"], days: 7 }, "already_issued"],
  ["session-runs.issue-worker-token", { worker: "なまえ", sites: ["spare-pc"], days: 7 }, "invalid_name"],
  ["session-runs.rotate-worker-token", { worker: "concordia_worker_demo", days: 7 }],
  ["worker-tokens.approve-request", () => ({ code: code.yes })],
  ["worker-tokens.decline-request", () => ({ code: code.no })],
  ["worker-tokens.decline-request", { code: "AAAA-2222" }, "request_not_found"],
  ["session-runs.revoke-worker-token", { worker: "concordia_worker_spare" }],
  ["session-runs.issue-worker-token", { worker: "concordia_worker_spare", sites: ["spare-pc"], days: 7, reviews: true }],
  ["session-runs.revoke-worker-tokens-issued-by", (cc) => ({ issuedBy: cc.user })],
  ["fronts.revoke-person", { user: "someone" }],
];
export const closed = {};
export const unseen = { "taskflow.overview tasks[].execution.artifacts[]": "C++ 版は、委託の実行状況を Actio の写しに足さないので、いつも空。" };
