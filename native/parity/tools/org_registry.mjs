// P9 の 1 段め、組織の登録簿の口の期待値を TS 版で書き出す (計画の決定 59)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/org_registry.mjs > native/parity/fixtures/org_registry.json
// 動かすのは TS 版そのもの: src/api/{departments,teams,requester-profiles,subsidiary}.ts と repository を、移行を全部当てた node:sqlite の DB の上で呼ぶ (ts-db.mjs)。
// 時刻は 1 要求ごとに 1 秒進む決まった値、ID は出た順の番号に置き換える (C++ のテストは同じ番号を作る)。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
delete process.env.CONCORDIA_THINKING_MESSAGES_ENABLED;
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { DepartmentsRepo } = await load("db/departments-repo.ts");
const { TeamsRepo } = await load("db/teams-repo.ts");
const { RequesterProfilesRepo } = await load("db/requester-profiles-repo.ts");
const { SubsidiaryRepo } = await load("db/subsidiary-repo.ts");
const { DepartmentService } = await load("departments/service.ts");
const { departmentsRouter } = await load("api/departments.ts");
const { teamsRouter } = await load("api/teams.ts");
const { requesterProfilesRouter } = await load("api/requester-profiles.ts");
const { subsidiaryRouter } = await load("api/subsidiary.ts");
const { projectCodesRouter } = await load("api/project-codes.ts");
const { ProjectCodesRepo } = await load("db/project-codes-repo.ts");
const { isSpawnProvider } = await load("control/spawner.ts");

let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
const { db, raw } = await openTsDb(load);
const seed = [
  "INSERT INTO use_cases(id, name, slug, format, work_mode, created_at, updated_at) VALUES ('uc-1', 'u1', 'u1', 'f', 'edit', 1, 1), ('uc-old', 'u2', 'u2', 'f', 'edit', 1, 1)",
  "UPDATE use_cases SET archived_at = 5 WHERE id = 'uc-old'",
  "INSERT INTO project_codes(code, project, repo_path, repo_origin, added_by, created_at, updated_at) VALUES ('Al', 'Alpha', '/w/al', 'https://github.com/A/One', 't', 1, 1), ('Be', 'Beta', '/w/be', NULL, 't', 1, 1), ('Ga', 'gamma', '/w/ga', 'https://github.com/a/ga', 't', 1, 1)",
];
for (const sql of seed) raw.exec(sql);

const departments = new DepartmentsRepo(db);
const teams = new TeamsRepo(db);
const subsidiaries = new SubsidiaryRepo(db);
const service = new DepartmentService({ repo: departments,
  useCases: { isAssignable: async (id) => raw.prepare("SELECT id FROM use_cases WHERE id = ? AND archived_at IS NULL").get(id) !== undefined },
  organizations: { exists: async (id) => await subsidiaries.find(id) !== null, projects: async (id) => subsidiaries.listProjects(id) } });
const projectCodes = new ProjectCodesRepo(db);
await projectCodes.ready;
const routers = {
  "/v1/project-codes": projectCodesRouter({ repo: projectCodes, resolveWorkspaceRoots: () => ["/w"], teams, subsidiaries }),
  "/v1/departments": departmentsRouter({ repo: departments, service, isKnownProvider: isSpawnProvider, globalOutput: () => ({ thinking: false }),
    isActiveTemplate: (name) => raw.prepare("SELECT 1 AS n FROM delegation_templates WHERE call_name = ? AND is_active = 1").get(name) !== undefined }),
  "/v1/teams": teamsRouter(teams, (c, next) => next(), undefined, subsidiaries, departments),
  "/v1/requester-profiles": requesterProfilesRouter({ repo: new RequesterProfilesRepo(db) }),
  "/v1/subsidiaries": subsidiaryRouter({ repo: subsidiaries, delegationRepo: null, manager: { isRunning: () => false, stop: async () => ({ ok: true, status: "already_stopped" }) },
    secretBox: { encrypt: (v) => `enc:${v}` }, teams }),
};

const ids = new Map();
const number = (text) => text.replace(/(dept_|team_|rp_)?([0-9a-f]{32}|[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})/g, (whole, prefix = "", uuid) => {
  if (!ids.has(uuid)) ids.set(uuid, String(ids.size + 1));
  return `${prefix}n${ids.get(uuid)}`;
});
const steps = [];
// target と body の中の {名前} は、前の手順で save した ID に置き換える
const saved = {};
async function step(method, target, body, save) {
  now += 1000;
  const fill = (value) => (value === undefined ? undefined : JSON.parse(JSON.stringify(value).replace(/\{(\w+)\}/g, (_, name) => saved[name] ?? `{${name}}`)));
  const real = fill(target);
  const [prefix, router] = Object.entries(routers).find(([p]) => real === p || real.startsWith(`${p}/`) || real.startsWith(`${p}?`));
  const rest = real.slice(prefix.length);
  const result = await callRoute(router, method, rest.startsWith("/") ? rest : `/${rest}`, fill(body));
  const parsed = JSON.parse(result.body);
  // 管理の一覧は、割り当てに関わる所だけを残す (ほかの列は project_codes の期待値で見る)
  if (real === "/v1/project-codes/admin") parsed.entries = parsed.entries.map(({ code, teams, subsidiaries }) => ({ code, teams, subsidiaries }));
  if (parsed.project_code) parsed.project_code = { code: parsed.project_code.code };
  if (save) saved[save] = (parsed.department ?? parsed.team ?? parsed.profile ?? parsed.subsidiary).id;
  steps.push(JSON.parse(number(JSON.stringify({ at: now, method, target: real, ...(body === undefined ? {} : { body: fill(body) }), status: result.status, response: parsed }))));
}
const get = (target) => step("GET", target);
const post = (target, body, save) => step("POST", target, body, save);
const patch = (target, body) => step("PATCH", target, body);

// 子会社
await get("/v1/subsidiaries");
for (const body of [undefined, 5, {}, { name: "" }, { name: "x", platform: "line" }, { name: "a", projects: [""] }, { name: "a", enabled: "yes" }, { name: "ok", default_team_id: "t" }]) await post("/v1/subsidiaries", body);
await post("/v1/subsidiaries", { name: "glab", display_name: "G Lab", enabled: true, guild_id: "123456789012345678", bot_token: " tok ", app_token: "", projects: [" Alpha ", "beta", "alpha"] }, "glab");
await post("/v1/subsidiaries", { name: "glab" });
await post("/v1/subsidiaries", { name: "G Lab!!", mode: "desk", guard_model: " ", guard_scope: "scope" }, "desk");
await post("/v1/subsidiaries", { name: "G Lab" });
await post("/v1/subsidiaries", { name: "123 go" });
await post("/v1/subsidiaries", { name: "テスト", display_name: "Test Co" });
await post("/v1/subsidiaries", { name: "z".repeat(70) });
await get("/v1/subsidiaries");
await get("/v1/subsidiaries/nope");
await get("/v1/subsidiaries/{glab}");
await patch("/v1/subsidiaries/nope", {});
await patch("/v1/subsidiaries/{glab}", { platform: 1, enabled: null });
await patch("/v1/subsidiaries/{glab}", { name: "ignored", display_name: "", bot_token: null, app_token: "xapp", enabled: false, projects: ["Alpha", "Gamma"], guard_model: "opus" });
await patch("/v1/subsidiaries/{glab}", { default_team_id: "nope" });
for (const body of [{}, [{ kind: "mail", target: "a" }], [{ kind: "discord", target: "1", more: 1 }]]) await step("PUT", "/v1/subsidiaries/{glab}/deploy-notify", body);
await step("PUT", "/v1/subsidiaries/{glab}/deploy-notify", [{ kind: "slack", target: " C1 " }, { kind: "discord", target: "9", enabled: false }, { kind: "subsidiary-channel", target: "" }]);
await step("PUT", "/v1/subsidiaries/nope/deploy-notify", []);
await step("PUT", "/v1/subsidiaries/{glab}/deploy-notify-projects", { projects: ["b", "A", "a"] });
await step("PUT", "/v1/subsidiaries/{glab}/deploy-notify-projects", { projects: "b" });
for (const body of [{}, { platform: "discord", platform_user_id: "u1", user_label: "U", reason: "r" }, { platform: "discord", platform_user_id: "u1" }, { platform: "slack", platform_user_id: "u2" }]) await post("/v1/subsidiaries/{glab}/locks", body);
await get("/v1/subsidiaries/{glab}/locks");
await step("DELETE", "/v1/subsidiaries/{glab}/locks/discord/u1");
await step("DELETE", "/v1/subsidiaries/{glab}/locks/discord/u1");
await get("/v1/subsidiaries/{glab}/requests?limit=2");
await get("/v1/subsidiaries/nope/requests");

// 部署
await get("/v1/departments");
await get("/v1/departments/nope");
const bad = [undefined, {}, { name: "", slug: "A b", more: 1 }, { name: "x", slug: "a--b", sort_order: 1.5 }, { name: "x", slug: "x", settings: { launch: { template: "t", provider: "claude", project: "Zed" }, projects: ["Alpha", "alpha"] } },
  { name: "x", slug: "x", settings: { output: { thinking: "maybe" }, consult_roles: [{ role: "", folder: "boss" }], more: 1 } }, { name: "x", slug: "x", settings: { launch: { provider: "nothing" } } },
  { name: "x", slug: "x", settings: { launch: { template: "nothing" } } }, { name: "x", slug: "x", subsidiary_id: "nope" }, { name: "x", slug: "x", use_case_id: "uc-old" }, { name: "x", slug: "x", use_case_id: "nope" },
  { name: "x", slug: "x", subsidiary_id: "{glab}", settings: { projects: ["alpha", "Zed"] } }, { name: 5, slug: null, is_default: "yes", description: "x".repeat(2001), rules_text: 1 }];
for (const body of bad) await post("/v1/departments", body);
await post("/v1/departments", { name: " General ", slug: "general", is_default: true, use_case_id: "uc-1" }, "general");
await post("/v1/departments", { name: "General 2", slug: "general" });
await post("/v1/departments", { name: "Eng", slug: "eng", description: "d", rules_text: "rules", sort_order: -5, is_default: true, settings: { launch: { provider: "claude", model: " m ", project: "alpha" }, projects: ["Alpha", "Beta"],
  output: { thinking: "on", cost_report: "off" }, private: { enabled: true }, budget: { gone: 1 }, consult_roles: [{ role: "Dir", folder: "planner" }] } }, "eng");
await post("/v1/departments", { name: "Sub", slug: "general", subsidiary_id: "{glab}", settings: { projects: ["alpha"] } }, "sub");
await get("/v1/departments");
await get("/v1/departments?subsidiary_id=%20{glab}%20");
await get("/v1/departments?all_organizations=1");
await get("/v1/departments/{eng}");
await patch("/v1/departments/nope", { name: "x" });
await patch("/v1/departments/{eng}", { subsidiary_id: null });
await patch("/v1/departments/{eng}", { slug: "general" });
await patch("/v1/departments/{sub}", { settings: { projects: ["Zed", "gamma"] } });
await patch("/v1/departments/{eng}", { name: "Engineering", slug: "eng", settings: { audience: "non-engineer" }, use_case_id: "uc-1", sort_order: 3 });
await patch("/v1/departments/{eng}", { use_case_id: null });
await patch("/v1/departments/{eng}", {});
await post("/v1/departments/{eng}/archive");
await post("/v1/departments/{eng}/archive");
await patch("/v1/departments/{eng}", { is_default: true });
await get("/v1/departments?include_archived=1");
await post("/v1/departments/{eng}/restore");
await patch("/v1/departments/{general}", { is_default: true });
await patch("/v1/departments/{eng}", { is_default: true });
await post("/v1/departments/nope/archive");
await get("/v1/departments");

// チーム
const badTeams = [undefined, {}, { name: "x", slug: "x", repos: ["a", "a"] }, { name: "x", slug: "x", settings: { more: 1, revisor_lane: "none", pr_rules: { base: "a..b", push: "x" }, extra_channels: ["目標"], discord_role_names: ["@a", "@a"] } },
  { name: "x", slug: "x", settings: { discord_member_tags: { Lead: ["", "t".repeat(33)] } } }, { name: "x", slug: "x", settings: { discord_role_names: ["Dev"], discord_member_tags: { Lead: ["ok"] } } },
  { name: "x", slug: "x", subsidiary_id: "nope" }, { name: "x", slug: "x", department_id: "nope" }, { name: "x", slug: "x", department_id: "{sub}" }];
for (const base of ["-a", "a//b", "a/.b", "a.lock", "a/b.", "a@{b", "a b"]) badTeams.push({ name: "x", slug: "x", settings: { pr_rules: { base, push: "revisor" } } });
for (const body of badTeams) await post("/v1/teams", body);
await post("/v1/teams", { name: "Core", slug: "core", department_id: "{eng}", repos: ["https://github.com/A/One", "b"], rules_text: "r", settings: { extra_channels: [" 雑談 ", "x"], discord_role_names: [" Dev ", "Lead"], discord_member_tags: { Dev: ["🎮", "c"] },
  pr_rules: { base: " main ", push: "revisor" }, test_policy: "confirm-queue", vibes_defaults: { claim_sec: 5 } }, more: 1 }, "core");
await post("/v1/teams", { name: "Lab", slug: "lab", subsidiary_id: "{glab}", department_id: "{sub}" }, "lab");
await get("/v1/teams");
await get("/v1/teams?subsidiary_id={glab}");
await patch("/v1/teams/nope", { name: "x" });
await patch("/v1/teams/{core}", { slug: "" });
await patch("/v1/teams/{core}", { department_id: "{sub}" });
await patch("/v1/teams/{core}", { name: "Core 2", subsidiary_id: "{glab}", department_id: null, repos: [] });
await patch("/v1/teams/{core}", { settings: { worktree: "allowed" }, repos: ["z", "a"] });
await patch("/v1/teams/{core}", {});
await post("/v1/teams/core/suspend");
await post("/v1/teams/{core}/suspend");
await post("/v1/teams/core/resume");
await post("/v1/teams/nope/resume");
await patch("/v1/subsidiaries/{glab}", { default_team_id: "{core}" });
await patch("/v1/subsidiaries/{glab}", { default_team_id: "{lab}" });
await get("/v1/subsidiaries/{glab}");
await step("DELETE", "/v1/subsidiaries/{glab}");
await step("DELETE", "/v1/subsidiaries/{desk}");
await step("DELETE", "/v1/subsidiaries/{desk}");
await get("/v1/subsidiaries");

// 依頼者メモ
await get("/v1/requester-profiles");
for (const body of [undefined, {}, { platform: "line", platform_user_id: "a b" }, { platform: "slack", platform_user_id: "U1", more: 1 }, { platform: "slack", platform_user_id: "U1", display_name: "x".repeat(101) }]) await step("PUT", "/v1/requester-profiles", body);
await step("PUT", "/v1/requester-profiles", { platform: "slack", platform_user_id: " U1 ", display_name: "Aki", notes: "n" }, "aki");
await step("PUT", "/v1/requester-profiles", { subsidiary_id: null, platform: "slack", platform_user_id: "U1", role_title: "PM", notes: "" });
await step("PUT", "/v1/requester-profiles", { subsidiary_id: "{glab}", platform: "discord", platform_user_id: "9" });
await get("/v1/requester-profiles");
await get("/v1/requester-profiles?subsidiary_id={glab}");
await step("DELETE", "/v1/requester-profiles/{aki}");
await step("DELETE", "/v1/requester-profiles/{aki}");

// プロジェクトの割り当て
const put = (target, body) => step("PUT", target, body);
const admin = () => get("/v1/project-codes/admin");
await admin();
for (const body of [undefined, {}, { team_ids: [""] }, { team_ids: ["{core}"], more: 1 }]) await put("/v1/project-codes/Al/team", body);
await put("/v1/project-codes/No/team", { team_ids: [] });
await put("/v1/project-codes/Be/team", { team_ids: ["{core}"] });
await put("/v1/project-codes/Al/team", { team_ids: ["{core}", "nope"] });
await put("/v1/project-codes/Al/team", { team_ids: ["core"] });
await put("/v1/project-codes/Al/team", { team_ids: ["{lab}", " {core} ", "{lab}"] });
await put("/v1/project-codes/Ga/team", { team_ids: ["{core}"] });
await put("/v1/project-codes/Al/subsidiary", { subsidiary_ids: 1 });
await put("/v1/project-codes/No/subsidiary", { subsidiary_ids: [] });
await put("/v1/project-codes/Al/subsidiary", { subsidiary_ids: ["nope"] });
await put("/v1/project-codes/Be/subsidiary", { subsidiary_ids: ["{glab}", "{glab}"] });
await admin();
const notify = (ids) => ({ enabled: true, hq: false, subsidiary_scope: "selected", subsidiary_ids: ids });
await patch("/v1/project-codes/Al", { deploy_notification: notify(["nope"]) });
await patch("/v1/project-codes/Al", { release_notification: notify(["{glab}"]) });
await patch("/v1/project-codes/Al", { repo_origin: "https://github.com/a/two", project: "Alpha2" });
await admin();
await patch("/v1/project-codes/Al", { project: "alpha2", repo_origin: "https://github.com/A/TWO" });
await patch("/v1/project-codes/Al", { project: "Alpha3", repo_origin: "https://github.com/a/ga" });
await patch("/v1/project-codes/Be", { project: "Bee" });
await patch("/v1/project-codes/Ga", { repo_origin: null });
await admin();
await step("DELETE", "/v1/project-codes/Be");
await step("DELETE", "/v1/project-codes/Be");
await put("/v1/project-codes/Al/team", { team_ids: ["{core}"] });
await step("DELETE", "/v1/project-codes/Al");
await admin();
await get("/v1/teams?subsidiary_id={glab}");
await get("/v1/teams");
await get("/v1/subsidiaries/{glab}");

const TABLES = ["teams", "team_repos", "departments", "requester_profiles", "subsidiaries", "subsidiary_projects", "subsidiary_deploy_notify", "subsidiary_deploy_projects", "subsidiary_locks", "subsidiary_requests",
  "team_surfaces", "team_audit_posts", "team_role_assignment_audits", "team_role_assignment_outcomes", "team_goal_announcements"];
process.stdout.write(`${JSON.stringify({ seed, tables: Object.fromEntries(TABLES.map((t) => [t, tableColumns(raw, t)])), steps }, null, 1)}\n`);
