// P8 の設定の登録簿と運転の設定の期待値を TS 版で書き出す (計画の決定 52)。
//   node --experimental-transform-types --no-warnings native/parity/tools/settings.mjs > native/parity/fixtures/settings.json
// パッケージは入れない。動かすのは TS 版そのもの: 項目の定義 (src/config/settings/definitions)、値の解決 (resolve・registry)、
// 更新の検査 (apply の prepareSettingUpdate)、運転の設定 (src/admin/state.ts。値の置き場所はメモリの MemorySettingsStore)。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { SETTING_DEFINITIONS } = await load("config/settings/definitions/index.ts");
const { listSettingsBySection } = await load("config/settings/registry.ts");
const { prepareSettingUpdate } = await load("config/settings/apply.ts");
const { AdminState } = await load("admin/state.ts");
const { MemorySettingsStore } = await load("admin/settings-store.ts");
const { dedupeWorkspaceRoots, readExtraWorkspaceRoots } = await load("config/workspace-roots.ts");

const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));
const out = {};

// ---- 値の解決。rows は [表, キー, 値] ----
const envOf = (kind) => ({ boolean: " 1 ", integer: " 42.9 ", string: " from env ", "string-list": "a; b ;;c,d\ne", enum: "env-value", secret: "s3cret", json: "{}" })[kind];
const dbOf = (kind) => ({ boolean: "true", integer: "17", string: " kept as is ", "string-list": '[" x ","","y",3]', enum: "db-value", secret: "enc", json: '{"a":"b","c":1}' })[kind];
const storeOf = (d) => d.dbStore ?? (d.section === "discord" || d.section === "slack" ? d.section : "meta");
const allEnv = Object.fromEntries(SETTING_DEFINITIONS.filter((d) => d.envName).map((d) => [d.envName, envOf(d.kind)]));
const allRows = SETTING_DEFINITIONS.filter((d) => d.dbKey).map((d) => [storeOf(d), d.dbKey, dbOf(d.kind)]);
const odd = { boolean: "yes", integer: "abc", string: "  ", "string-list": "[broken; json", enum: "   ", secret: " ", json: "[1]" };
const oddRows = SETTING_DEFINITIONS.filter((d) => d.dbKey).map((d) => [storeOf(d), d.dbKey, odd[d.kind]]);
const readerOf = (rows) => {
  // createSettingsDbReader と同じく、空白だけの値は未設定
  const find = (store) => (key) => {
    const row = rows.findLast((r) => r[0] === store && r[1] === key);
    return row && row[2].trim() !== "" ? row[2] : null;
  };
  return { readMeta: find("meta"), readDiscord: find("discord"), readSlack: find("slack"), readRevisor: find("revisor"), readGithub: find("github") };
};
out.resolve = [
  { name: "nothing set", env: {}, rows: [] },
  { name: "all from env", env: allEnv, rows: [] },
  { name: "all from db", env: allEnv, rows: allRows },
  { name: "odd db values", env: {}, rows: oddRows },
].map((c, index) => {
  const sections = plain(listSettingsBySection(readerOf(c.rows), c.env));
  // 定義の全ての欄は最初の場合だけに残し、後は値と出所だけにする (期待値のファイルを小さく保つ)
  if (index === 0) return { ...c, sections };
  const settings = sections.flatMap((section) => section.settings);
  return { ...c, values: Object.fromEntries(settings.map(({ key, value, storedValue, set, source }) => [key, { value, storedValue, set, source }])) };
});

// ---- 更新の検査 ----
const values = [null, true, false, 0, 1, -1, 2.5, 60, 1e9, "", "  ", " text ", "https://example.com", "x".repeat(40), "a b".repeat(20), "23:59", "24:00", "9:05", "9:5",
  "invoice-check", "9bad", "name\u200b", "取引先", "é".repeat(100), "é".repeat(101), "👨‍👩‍👧", [], ["a", " b ", ""], ["a", 1], {}, "auto", "prod"];
const lists = {
  "services.notion_map_roots": [["37ee328c2b5b4a488bbb35f02f34f2ca ゲーム"], ["37ee328c-2b5b-4a48-8bbb-35f02f34f2ca"], ["nope"], ["https://x.notion.site/Page-37EE328C2B5B4A488BBB35F02F34F2CA name"], ["zz 37ee328c2b5b4a488bbb35f02f34f2ca"]],
  "services.line_webhook_targets": [["broken"], ["main svc https://example.com/hook"], ["a", "b"]],
  "services.discord_chat_relay_targets": [["broken"], ["svc 123456789012345678 https://example.com/x"], ["a", "b"]],
};
out.prepare = { values, cases: [] };
for (const d of [...SETTING_DEFINITIONS.filter((x) => x.editable), ...SETTING_DEFINITIONS.filter((x) => !x.editable).slice(0, 12), ...SETTING_DEFINITIONS.filter((x) => x.kind === "json"), { key: "no.such.key" }]) {
  const extra = lists[d.key] ?? [];
  // 通れば [表, DB のキー, 値, 秘密か]、断れば error そのまま
  const results = [...values, ...extra].map((value) => {
    const r = prepareSettingUpdate(d.key, value);
    return r.ok ? [r.update.target, r.update.dbKey, r.update.stored, r.update.secret] : r.error;
  });
  out.prepare.cases.push({ key: d.key, extra, results: plain(results) });
}

// ---- 運転の設定 ----
const defaultsOf = (env) => {
  const ludiarsRoot = (env.LUDIARS_ROOT ?? "").trim();
  const workspaceRoot = (env.CONCORDIA_WORKSPACE_ROOT ?? "").trim() || ludiarsRoot;
  return {
    workspaceRoot, workspaceRoots: dedupeWorkspaceRoots([workspaceRoot, ...readExtraWorkspaceRoots(env)]),
    githubOrg: (env.CONCORDIA_GITHUB_ORG ?? "").trim() || (ludiarsRoot ? "LUDIARS" : ""),
    reactionWorkflowEnabled: env.CONCORDIA_REACTION_WORKFLOW === "1", ccWorkflowEnabled: env.CONCORDIA_CC_WORKFLOW === "1",
    lictorDevPath: workspaceRoot ? `${workspaceRoot}/Lictor` : "", reaperSessionEndGraceSec: Number(env.CONCORDIA_REAPER_SESSION_END_GRACE_SEC ?? "300"),
  };
};
async function withEnv(env, run) {
  const before = { ...process.env };
  Object.assign(process.env, env);
  try { return await run(); } finally {
    for (const key of Object.keys(env)) if (!(key in before)) delete process.env[key];
  }
}
const stateCases = [
  { name: "empty", env: {}, rows: {} },
  { name: "env defaults", env: { CONCORDIA_WORKSPACE_ROOT: "/w", CONCORDIA_WORKSPACE_ROOTS: "/x;/w/; /y", CONCORDIA_GITHUB_ORG: "Org", CONCORDIA_REACTION_WORKFLOW: "1", CONCORDIA_CC_WORKFLOW: "1",
    CONCORDIA_REAPER_SESSION_END_GRACE_SEC: "45", HARNESS_MAIN_PUSH_ALLOWLIST: "/a, /b\n/c", CONCORDIA_WORKFLOW_TASK_ENABLED: "off", CONCORDIA_WORKFLOW_GITHUB_ENABLED: "Yes", CONCORDIA_WORKFLOW_TEST_ENABLED: "maybe" }, rows: {} },
  { name: "ludiars root", env: { LUDIARS_ROOT: "/l" }, rows: {} },
  { name: "stored", env: { CONCORDIA_WORKSPACE_ROOT: "/w", HARNESS_MAIN_PUSH_ALLOWLIST: "/a" }, rows: {
    "admin.chat_muted": "0", "admin.rules_enabled": "true", "admin.workspace_roots": '[" /R ","/r/","/s",4,""]', "admin.github_org": " Stored ", "admin.reaction_workflow_enabled": "1",
    "admin.cc_workflow_enabled": "yes", "admin.revisor_auto_submit_enabled": "0", "admin.lictor_mode": "prod", "admin.lictor_dev_path": " /dev ", "admin.lictor_prod_exe": "C:/l.exe",
    "admin.daily_token_budget": "12.9", "admin.delegation_max_concurrency": "-3", "harness.strong_impl_models": '["a"," ",1,"b"]', "admin.mention_user_id": " 123 ", "harness.main_push_allowlist": '[" /z ",""]',
    "admin.cron_job_overrides": '{"j1":" call ","j2":"","j3":4}', "admin.delegation_watchdog_enabled": "0", "admin.delegation_watchdog_idle_sec": "99.5", "admin.delegation_watchdog_max_nudges": "abc",
    "admin.delegation_watchdog_unstarted_sec": "0", "admin.reaper_session_end_grace_sec": "7", "admin.delegation_finished_run_scan_enabled": "0", "admin.delegation_finished_run_auto_reap": "1",
    "admin.delegation_finished_run_grace_sec": "61", "admin.workflow.task.enabled": "NO", "admin.workflow.github.enabled": "1", "admin.workflow.daily.enabled": "?" } },
  { name: "broken values", env: { HARNESS_MAIN_PUSH_ALLOWLIST: "/a" }, rows: { "admin.workspace_roots": "nope", "admin.workspace_root": " /legacy ", "harness.main_push_allowlist": "{", "harness.strong_impl_models": "{}",
    "admin.cron_job_overrides": "[]", "admin.lictor_mode": "x" } },
];
out.state = [];
for (const c of stateCases) {
  const snapshot = await withEnv(c.env, async () => new AdminState(new MemorySettingsStore(c.rows), defaultsOf(c.env)).snapshot());
  out.state.push({ ...c, snapshot: plain(snapshot) });
}
// 書いた値の形 (setter の後の行)
{
  const rows = new Map();
  const state = new AdminState(new MemorySettingsStore(rows), {});
  await state.setChatMuted(false);
  await state.setRulesEnabled(true);
  await state.setCcWorkflowEnabled(true);
  await state.setRevisorAutoSubmitEnabled(false);
  await state.setWorkspaceRoots([" /a ", "/A/", "/b"]);
  await state.setGithubOrg(" org ");
  await state.setHarnessStrongImplModels([" m1 ", "", "m2"]);
  await state.setMentionUserId(" 55 ");
  await state.setWorkflowEnabled("inbox", false);
  await state.setDelegationWatchdogEnabled(false);
  await state.setDelegationWatchdogIdleSec(12.7);
  await state.setDelegationWatchdogMaxNudges(2);
  await state.setDelegationWatchdogUnstartedSec(1000000);
  out.written = Object.fromEntries(rows);
  out.write_errors = [];
  for (const value of [0, -1]) out.write_errors.push({ value, message: await state.setDelegationWatchdogIdleSec(value).then(() => null, (e) => e.message) });
}

process.stdout.write(`${JSON.stringify(out)}\n`);
