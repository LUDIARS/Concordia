// Domain: declarative-ui
// answers/org.json を本物の Cc で確かめる時の見本。書き方は ../answers.mjs の頭。
// Excubitor と Revisor は、この場の偽物 1 つが答える。名前と中身は全部作り物。
import { execFileSync } from "node:child_process";
import { randomBytes } from "node:crypto";
import { mkdirSync, mkdtempSync, rmSync } from "node:fs";
import http from "node:http";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { free_port } from "../../../native/tests/e2e/cernere.mjs";

// DB と別の所に置く物 (走行の世代の控えと、登録に使うリポジトリ)
const room = mkdtempSync(join(tmpdir(), "cc-ui-org-")), HOUR = 3_600_000;
process.on("exit", () => rmSync(room, { recursive: true, force: true }));
for (const name of ["alpha", "beta"]) { mkdirSync(join(room, "work", name), { recursive: true }); execFileSync("git", ["init", "-q", join(room, "work", name)]); execFileSync("git", ["-C", join(room, "work", name), "remote", "add", "origin", `https://github.com/example/${name}.git`]); }

const revisor = [{ repository: "example/alpha", rootPath: join(room, "work", "alpha"), baseRef: "main", workflow: "revisor", testCases: [{ name: "unit", command: "ctest", args: ["--test-dir", "build"], cwd: ".", timeoutMs: 600_000, kinds: ["code"], runtime: false, always: false }, { name: "docs", command: "node", args: ["check.mjs"], cwd: "docs", timeoutMs: 60_000, always: true }] }];
const mesh = () => {
  const now = Date.now(), at = now - 60_000;
  return { generated_at: now, stale_after_ms: 600_000, nodes: [{ node: "pc-a", peer_id: null, is_self: true, status: "up", stale: false, scan_completed_at: at }], coverage: [{ code: "ac", name: "Actio", project_code: null, nodes: [{ node: "pc-a", covered: true, health: "up", checked_at: at, stale: false }] }] };
};
const fake = http.createServer(async (ask, answer) => {
  const path = new URL(ask.url, "http://fake").pathname, sent = Buffer.concat(await ask.toArray()).toString();
  if (path === "/v1/repositories" && ask.method === "POST") { const body = JSON.parse(sent), at = revisor.find((one) => one.rootPath === body.root_path || one.repository === body.repository) ?? revisor[0]; if (body.test_cases) at.testCases = body.test_cases.map(({ timeout_ms, ...one }) => ({ ...one, timeoutMs: timeout_ms })); if (body.workflow) at.workflow = body.workflow; if (process.env.CC_UI_LOG) console.log(sent); }
  const told = path.startsWith("/api/v1/services/") ? { code: "revisor", name: "Revisor", state: "running", port: fake.address().port } : path === "/v1/repositories" ? { repositories: revisor, repository: revisor[0] } : path === "/api/v1/federation/mesh" ? mesh() : path === "/api/v1/peers" ? { peers: [] } : null;
  answer.writeHead(told ? 200 : 404, { "content-type": "application/json" }).end(JSON.stringify(told ?? { error: "not_found" }));
}).listen(0, "127.0.0.1");
await new Promise((done) => fake.once("listening", done));
fake.unref();
const gate = await free_port(), link = await free_port();

export const env = {
  CONCORDIA_ORG_WRITE: "1", CONCORDIA_PROJECT_CODES_WRITE: "1", CONCORDIA_BOUNTY: "1", CONCORDIA_MANAGEMENT: "1", CONCORDIA_NEXUS_HOOK_LOG: "1", CONCORDIA_DIRECTOR: "1",
  CONCORDIA_WORKSPACE_ROOT: join(room, "work"), CONCORDIA_EXCUBITOR_URL: `http://127.0.0.1:${fake.address().port}`,
  // 予算は、AI を頼む仕組みが動いている時だけある
  CONCORDIA_DELEGATED_THINKING: "1", CONCORDIA_SESSION_RUNS: "1", CONCORDIA_SESSION_RUN_SECRET: randomBytes(32).toString("hex"), CONCORDIA_SESSION_RUN_EPOCH_PATH: join(room, "epoch.json"),
  CONCORDIA_FEDERATION_LISTEN: "1", CONCORDIA_FEDERATION_LISTEN_HOST: "127.0.0.1", CONCORDIA_FEDERATION_LISTEN_PORT: String(link), CONCORDIA_WORKER_GATE_URL: "https://gate.e2e.example", CONCORDIA_WORKER_GATE_PORT: String(gate),
};

export const got = {};
let admin = true;
const plain = (input) => () => { admin = false; return input; }, back = (input) => () => { admin = true; return typeof input === "function" ? input() : input; };

export async function seed(cc) {
  // 管理トークンは画面の口からは付かない。付けた時の答えの形を見るためだけに足す
  const call = cc.call.bind(cc);
  cc.call = (method, path, body, more = {}) => call(method, path, body, admin ? { ...cc.asAdmin(), ...more } : more);
  const act = async (op, input) => { const told = await cc.act(op, input); if (told.status >= 300) throw new Error(`見本を作れない ${op}: ${told.status} ${JSON.stringify(told.body)}`); return told.body; };
  const db = new DatabaseSync(cc.dbPath), now = Date.now();
  db.exec("PRAGMA busy_timeout = 5000");
  const add = (table, rows) => rows.forEach((row) => db.prepare(`INSERT INTO ${table} (${Object.keys(row).join(",")}) VALUES (${Object.keys(row).map(() => "?").join(",")})`).run(...Object.values(row)));

  db.prepare("INSERT INTO revisor_config (key, value) VALUES ('workflow_token_enc', ?)").run("fake-token");
  for (const [code, name] of [["Al", "alpha"], ["Be", "beta"]]) await act("projects.register", { code, repo_path: join(room, "work", name) });

  await act("projects.update", { target: "Be", code: "Bt" });
  await act("projects.update", { target: "Bt", code: "Be" });

  // 子会社と、本社内の窓口
  const north = got.north = (await act("subsidiaries.create", { name: "north", display_name: "北の支店", guild_id: "100000000000000001", projects: ["alpha"], guard_scope: "文書の直しだけを受ける" })).subsidiary.id;
  await act("projects.update", { target: "Al", deploy_notification: { enabled: true, hq: true, subsidiary_scope: "selected", subsidiary_ids: [north] }, release_notification: { enabled: true, hq: false, subsidiary_scope: "selected", subsidiary_ids: [north] }, deploy_notify: [{ kind: "discord", target: "discord" }, { kind: "cc-channel", target: "" }] });
  await act("subsidiaries.create", { name: "front-desk", display_name: "社内の窓口", mode: "desk", enabled: true });
  got.spare = (await act("subsidiaries.create", { name: "spare" })).subsidiary.id;
  await act("subsidiaries.set-notice-projects", { id: north, projects: ["alpha"] });
  await call("PUT", `/v1/subsidiaries/${north}/deploy-notify`, [{ kind: "subsidiary-channel", target: "", enabled: true }, { kind: "slack", target: "slack", enabled: false }], cc.asAdmin());
  await act("subsidiaries.set-open-services", { id: north, sites: ["self"], services: [] });
  await act("subsidiaries.set-open-services", { id: north, sites: ["self"], services: [(await cc.read("subsidiaries.service-choices", { id: north })).data.services[0].key] });
  await call("POST", `/v1/subsidiaries/${north}/locks`, { platform: "discord", platform_user_id: "200000000000000001", user_label: "試す人", reason: "範囲の外の頼みが続いた" }, cc.asAdmin());
  add("subsidiary_requests", [["r-1", "allow", "", "[]", 0], ["r-2", "deny", "範囲の外の作業です", '["scope"]', 1]].map(([id, decision, reason, violations_json, locked], i) => ({ id, subsidiary_id: north, platform: "discord", platform_user_id: "200000000000000001", user_label: "試す人", instruction: i ? "サーバを止めてください" : "手引きの誤字を直してください", decision, reason, violations_json, locked, created_at: now - (i + 1) * HOUR })));
  db.exec("CREATE TABLE IF NOT EXISTS subsidiary_delegations (subsidiary_id TEXT NOT NULL, call_name TEXT NOT NULL, is_default INTEGER NOT NULL DEFAULT 0, title TEXT NOT NULL DEFAULT '', description TEXT NOT NULL DEFAULT '', target_provider TEXT NOT NULL DEFAULT 'claude', model TEXT, prompt_template TEXT NOT NULL DEFAULT '', input_schema TEXT NOT NULL DEFAULT '[]', default_cwd TEXT, project TEXT, emoji TEXT NOT NULL DEFAULT '', created_at INTEGER NOT NULL, updated_at INTEGER NOT NULL, PRIMARY KEY (subsidiary_id, call_name))");
  add("subsidiary_delegations", [{ subsidiary_id: north, call_name: "fix-docs", is_default: 1, title: "文書を直す", description: "手引きの直し", project: "alpha", prompt_template: "頼まれた所だけを直す", created_at: now, updated_at: now }, { subsidiary_id: north, call_name: "check", title: "確かめる", default_cwd: "/work/alpha", created_at: now, updated_at: now }]);

  // 部署・チーム・人
  const made = await call("POST", "/v1/use-cases", { name: "問い合わせ", slug: "ask", format: (await call("GET", "/v1/use-cases/formats")).body.formats[0].key }, cc.asAdmin());
  const desk = got.desk = (await act("departments.create", { name: "相談課", slug: "desk" })).department.id;
  const old = (await act("departments.create", { name: "前の課", slug: "old" })).department.id;
  await act("departments.create", { name: "北の総務", slug: "general", subsidiary_id: north });
  const settings = { launch: { provider: "claude", model: "default", project: "alpha" }, projects: ["alpha"], output: { thinking: "off" }, private: { enabled: true, approver_min_role: "manager" }, consult_roles: [{ role: "企画", folder: "planner" }] };
  await act("departments.update", { id: desk, description: "社内の相談を受ける", settings, rules_text: "- 短く答える", is_default: true, use_case_id: made.body.use_case.id });
  await act("departments.archive", { id: old });
  const tools = got.tools = (await act("teams.create", { name: "道具チーム", slug: "tools", repos: ["https://github.com/example/alpha.git"] })).team.id;
  await act("teams.update", { id: tools, settings: { revisor_lane: "github", visibility: "public", pr_rules: { base: "develop", push: "revisor" }, discord_role_names: ["道具"], discord_member_tags: { 道具: ["cpp"] }, extra_channels: ["道具の相談"], vibes_defaults: { claim_sec: 600 } }, rules_text: "- 直す前に試験を足す" });
  got.northTeam = (await act("teams.create", { name: "北チーム", slug: "north-team", subsidiary_id: north })).team.id;
  await act("teams.create", { name: "止めたチーム", slug: "stopped" }).then((made) => call("POST", `/v1/teams/${made.team.id}/suspend`, {}, cc.asAdmin()));
  await call("POST", "/v1/harness-rules", { kind: "block", title: "秘密", description: "鍵の入ったファイルに触れない", team_id: tools }, cc.asAdmin());
  await act("staff.add", { platform: "discord", platform_user_id: "200000000000000002", display_name: "見本の人", role: "manager", note: "夜は不在" });
  await act("staff.add", { platform: "slack", platform_user_id: "U0001", role: "staff" });
  await act("requesters.save", { platform: "discord", platform_user_id: "200000000000000002", display_name: "見本の人", skill_level: "中級", role_title: "企画", activities: "遊びの企画", notes: "図があると早い" });
  got.profile = (await act("requesters.save", { platform: "slack", platform_user_id: "U0001", subsidiary_id: north })).profile.id;

  add("director_cases", [{ id: "case-org", title: "道具を 1 つにまとめる", goal: "1 つの命令で全部できる", project: "alpha", created_at: now - HOUR, updated_at: now - HOUR, team_id: tools }]);
  add("director_steps", [["plan", "設計を書く", "completed"], ["implement", "まとめる", "blocked"], ["review", "審査に出す", "pending"]].map(([kind, title, status], i) => ({ id: `org-step-${i}`, case_id: "case-org", sequence: i + 1, kind, title, status, created_at: now, updated_at: now })));
  add("nexus_hook_events", [["gate", "deny", "Bash", "main-push"], ["block", "warn", "Edit", "many-repos"], ["inject", "allow", null, null]].map(([event, decision, tool, reason_code], i) => ({ site_id: "pc-a", event_id: `h-${i}`, run_id: "run-1", hook: "PreToolUse", event, decision, tool, reason_code, project_key: "alpha", occurred_at: now - i * HOUR, duration_ms: 12, received_at: now })));

  // 予算
  await act("budget.set-org", { vendor: "anthropic", day: { usd: 5, turns: 100 }, month: { usd: 100, turns: null }, reserve_usd: 10.5, reason: "初めの上限" });
  await act("budget.set-self", { day: { usd: 2, turns: null }, month: { usd: 40, turns: null }, reason: "" });
  add("org_budget_ledger", [{ id: "l-1", at: now - HOUR, reserved_at: now - HOUR, launch_kind: "self", vendor: "anthropic", model: "model-a", org_tier: "org:anthropic", company_tier: "company:hq", subject_tier: "self", day_key: "2027-01-02", month_key: "2027-01", input_tokens: 1200, output_tokens: 300, cache_read_tokens: 50, micro_usd: 12_500, turns: 1, reserved_micro_usd: 20_000, price_version: "v1", estimated: 1 }]);
  add("org_budget_refusals", [{ bucket_start: now, reason: "org_tier", stage: "call", tier_key: "org:anthropic", count: 3, first_at: now - HOUR, last_at: now }]);

  // バグ報告
  add("bounty_events", [{ id: "be-1", title: "冬の虫取り", starts_at: now - 24 * HOUR, ends_at: now + 24 * HOUR, projects_json: '["Al"]', channels_json: '["discord","session"]', guidance: "小さな事でもどうぞ", created_by: "webui-admin", created_at: now, updated_at: now }, { id: "be-2", title: "秋の虫取り", starts_at: now - 90 * 24 * HOUR, ends_at: now - 60 * 24 * HOUR, projects_json: '["Be"]', channels_json: '["cocoiru"]', created_by: "webui-admin", created_at: now, updated_at: now }]);
  add("bounty_reporters", [{ id: "p-1", platform: "discord", platform_user_id: "200000000000000002", public_name: "見本の人", created_at: now, updated_at: now }]);
  const report = (id, status, more) => ({ id, project_code: "Al", reporter_kind: "person", reporter_id: "p-1", recipient_reporter_id: "p-1", what_happened: "保存を 2 回押すと、行が 2 つできる。", intake_platform: "discord", intake_key: id, status, received_at: now - HOUR, updated_at: now, ...more });
  add("bounty_reports", [
    report("bug-1", "received", { triage_failures: 3, triage_escalated_at: now - HOUR, repro_steps: "1. 開く\n2. 保存を 2 回押す", event_id: "be-1" }),
    report("bug-2", "accepted", { verdict: "accepted", verdict_reason: "再現した", severity: "s2", sensitive: 0, self_inflicted: 0, hotfix_eligible: 1, public_title: "保存で行が増える", public_summary: "保存の直し", actio_task_error: "つながらない" }),
    report("bug-3", "rejected", { verdict: "rejected", verdict_reason: "決まった動き", appeal_requested_at: now - HOUR, appeal_reason: "手引きと違う" }),
    report("bug-4", "fix_submitted", { verdict: "accepted", severity: "s1", actio_task_ref: "t-9", fix_pr: "12", hotfix_run_id: "run-9", hotfix_started_at: now - HOUR }),
  ]);
  add("bounty_report_events", [["received", null, "received", "system", null], ["triage_result", "received", "accepted", "ai", "run-3"]].flatMap(([kind, from_value, to_value, actor_kind, actor_id], i) => ["bug-1", "bug-2"].map((report_id) => ({ report_id, kind, from_value, to_value, actor_kind, actor_id, created_at: now - HOUR + i }))));

  // dots に任せる任務
  const mission = got.mission = (await act("missions.create", { name: "見本の任務", project_codes: ["Al"], goal: "使いやすさを上げる", allowed_kinds: ["discussion"], human_gate_kinds: ["spec_change"], requires_effect_check: true })).mission.id;
  const asked = (id, state, more = {}) => ({ id, mission_id: mission, request_key: `key-${id}`, kind: "spec_change", project_code: "Al", target_key: "保存の画面", purpose: "保存の迷いを減らす", completion_criteria: "1 回で保存できる", evidence_seqs: "[1]", rationale: "声が 3 件", state, created_at: now, updated_at: now, ...more });
  add("management_requests", [asked("q-1", "waiting_human"), asked("q-2", "outcome_recorded", { outcome_summary: "保存を 1 回にした", outcome_refs: '["https://github.com/example/alpha/pull/3"]' }), asked("q-3", "accepted"), asked("q-4", "launch_failed", { error: "始められませんでした" }), asked("q-5", "waiting_human"), asked("q-6", "accepted")]);
  db.close();
}

const ofNorth = () => ({ id: got.north }), ofTools = () => ({ id: got.tools });
export const reads = {
  "departments.list": () => [{ include_archived: "1", subsidiary_id: " " }, { include_archived: "1", subsidiary_id: got.north }],
  "departments.get": () => ({ id: got.desk }),
  "teams.list": () => [{}, { subsidiary_id: got.north }],
  "requesters.list": () => [{}, { subsidiary_id: got.north }],
  "subsidiaries.get": () => [{ id: got.north }, { id: got.spare }],
  "subsidiaries.open-services": ofNorth,
  "subsidiaries.service-choices": ofNorth,
  "bounty.reports": [{}, { status: "received", project: "Al", company: "hq", event: "be-1", limit: 50, offset: 0 }],
  "bounty.report": [{ id: "bug-1" }, { id: "bug-2" }, { id: "bug-3" }, { id: "bug-4" }],
  "projects.review-tests": { code: "Al" },
  "hooks.list": [{}, { decision: "deny", event: "gate", limit: 100 }],
};
const actor = "web:見本の人";
export const acts = [
  ["departments.create", plain({ name: "x", slug: "x" }), "admin_token_required"],
  ["departments.create", back({ name: "技術課", slug: "tech" })],
  ["departments.create", { name: "同じ名前", slug: "desk" }, "department_slug_taken"],
  ["departments.update", () => ({ id: got.desk, name: "相談の課", use_case_id: null, sort_order: 3 })],
  ["departments.archive", () => ({ id: got.desk })],
  ["departments.restore", () => ({ id: got.desk })],
  ["teams.create", { name: "絵のチーム", slug: "art" }],
  ["teams.create", { name: "同じ", slug: "art" }, "team_slug_taken"],
  ["teams.update", () => ({ ...ofTools(), name: "道具のチーム", repos: [] })],
  ["staff.add", { platform: "discord", platform_user_id: "200000000000000009", role: "executive" }],
  ["staff.update", { platform: "slack", platform_user_id: "U0001", role: "manager", note: "" }],
  ["staff.update", { platform: "slack", platform_user_id: "none", note: "x" }, "not_found"],
  ["staff.remove", { platform: "slack", platform_user_id: "U0001" }],
  ["requesters.save", { platform: "discord", platform_user_id: "200000000000000009" }],
  ["requesters.remove", () => ({ id: got.profile })],
  ["requesters.remove", { id: "none" }, "profile_not_found"],
  ["subsidiaries.create", { name: "south" }],
  ["subsidiaries.create", { name: "south" }, "name_taken"],
  ["subsidiaries.update", () => ({ ...ofNorth(), enabled: true, default_team_id: got.northTeam, projects: ["alpha", "beta"], channel_id: null })],
  ["subsidiaries.update", () => ({ ...ofNorth(), default_team_id: got.tools }), "default_team_not_owned_by_subsidiary"],
  ["subsidiaries.unlock", () => ({ ...ofNorth(), platform: "discord", platform_user_id: "200000000000000001" })],
  ["subsidiaries.set-notice-projects", () => ({ ...ofNorth(), projects: [] })],
  ["subsidiaries.set-open-services", () => ({ ...ofNorth(), sites: [], services: [] })],
  ["subsidiaries.set-open-services", () => ({ ...ofNorth(), sites: ["none"], services: [] }), "invalid_status_selection"],
  ["subsidiaries.remove", ofNorth, "subsidiary_has_teams"],
  ["subsidiaries.remove", () => ({ id: got.spare })],
  ["budget.org"], ["budget.self"], ["budget.switch"],
  ["budget.stop", { stopped: true, reason: "試し" }],
  ["budget.switch"],
  ["budget.set-org", { vendor: "openai", day: { usd: null, turns: null }, month: { usd: null, turns: null }, reserve_usd: 0 }, "invalid_config"],
  ["budget.set-org", { vendor: "openai", day: { usd: 1.5, turns: 10 }, month: { usd: 20, turns: null }, reserve_usd: 0 }],
  ["budget.set-self", { day: { usd: null, turns: null }, month: { usd: null, turns: null } }],
  ["budget.ledger", { limit: 50, offset: 0 }], ["budget.refusals", { limit: 50, offset: 0 }], ["budget.log", { limit: 50, offset: 0 }],
  ["bounty.judge", { id: "bug-1", verdict: "duplicate", duplicate_of: "bug-2", severity: "s3", reason: "同じ事" }],
  ["bounty.judge", { id: "bug-2", severity: null, self_inflicted: true, reason: "見直した" }],
  ["bounty.judge", { id: "bug-2", reason: "なし" }, "nothing_changed"],
  ["bounty.decide-appeal", { id: "bug-3", uphold: false, reason: "手引きどおり" }],
  ["bounty.decide-appeal", { id: "bug-3", uphold: false, reason: "もう一度" }, "no_pending_appeal"],
  ["bounty.retry-task", { id: "bug-2" }],
  ["bounty.retry-task", { id: "bug-4" }, "task_exists"],
  ["bounty.close", { id: "bug-4", evidence: "動かして確かめた" }],
  ["bounty.update-event", { id: "be-1", title: "冬の大虫取り", guidance: "", projects: ["Al", "Be"], channels: ["discord"] }],
  ["bounty.update-event", { id: "be-2", title: "x" }, "event_ended"],
  ["bounty.end-event", { id: "be-1" }],
  ["missions.create", { name: "別の任務", project_codes: ["Be"], goal: "調べる", allowed_kinds: ["investigation"] }],
  ["missions.update", () => ({ id: got.mission, autonomous_evaluation: true })],
  ["missions.stop", () => ({ id: got.mission })],
  ["missions.resume", () => ({ id: got.mission })],
  ["missions.renew-token", () => ({ id: got.mission })],
  ["missions.approve", { id: "q-1", actor }], ["missions.reject", { id: "q-5", actor }], ["missions.accept", { id: "q-2", actor }], ["missions.effect-confirmed", { id: "q-3", actor }], ["missions.effect-not-met", { id: "q-6", actor }],
  ["projects.register", { code: "Al", repo_path: join(room, "work", "beta") }, "project_code_conflict"],
  ["projects.register", { code: "Zz", repo_path: "/" }, "repository_outside_workspace"],
  ["projects.register", { code: "Be", repo_path: join(room, "work", "beta") }],
  ["projects.update", { target: "Al", domain_review: true, deploy_notification: { enabled: true, hq: true, subsidiary_scope: "none", subsidiary_ids: [] }, deploy_notify: [{ kind: "discord", target: "discord" }] }],
  ["projects.set-teams", () => ({ code: "Al", team_ids: [got.tools] })],
  ["projects.set-subsidiaries", () => ({ code: "Al", subsidiary_ids: [got.north] })],
  ["projects.set-review-mode", { code: "Al", workflow: "github" }],
  ["projects.set-review-mode", { code: "Be", workflow: "github" }, "revisor_not_registered"],
  ["projects.set-issue-flow", { code: "Al", enabled: true }],
  ["projects.set-public-issues", { code: "Al", enabled: true }],
  ["projects.add-review-test", { code: "Al", name: "lint", command: "npx", timeout_ms: 60_000, kinds: ["code"], runtime: false, always: true }],
  ["projects.add-review-test", { code: "Al", name: "lint", command: "npx" }, "revisor_test_case_exists"],
  ["projects.remove-review-test", { code: "Al", name: "lint" }],
  ["projects.remove", { code: "Be" }],
];
export const closed = {};
export const unseen = {};
