// P9 の 15 段め、リアクション操作 (RWF) の期待値を TS 版で書き出す (計画の決定 71)。
//   ZOD_DIR=<zod の場所> YAML_DIR=<js-yaml の場所> node --experimental-transform-types --no-warnings native/parity/tools/reactions.mjs > native/parity/fixtures/reactions.json
// 動かすのは TS 版そのもの: src/platform/reaction-workflow*.ts・src/admin/workflow-settings.ts・src/skills/catalog*.ts と、
// src/api/{register-chat,reaction-skill-workflows}.ts の口。
// 実行 (runs) は、セッションが無い・PowerShell と PR の口が無い組み立てで動かし、headless に渡した文と場所を記録する (C++ 版はそれを連合のタスク台帳に積む)。
import { mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync, writeFileSync } from "node:fs";
import { register } from "node:module";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
const work = realpathSync(mkdtempSync(join(tmpdir(), "cc-reactions-")));
const root = join(work, "root");
process.env.HOME = join(work, "home");
process.env.USERPROFILE = process.env.HOME;
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR, yamlDir: process.env.YAML_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const rwf = await load("platform/reaction-workflow.ts");
const capability = await load("platform/reaction-workflow-capability.ts");
const store = await load("platform/reaction-workflow-store.ts");
const { frameReactionMessageData, normalizeWorkflowEmoji } = await load("platform/reaction-workflow-plan.ts");
const { getReactionWorkflowReadiness } = await load("shared/reaction-workflow-readiness.ts");
const { WorkflowSettingsStore } = await load("admin/workflow-settings.ts");
const { SkillCatalogStore } = await load("skills/catalog-store.ts");
const { parseSkillDocument, readSkillBody } = await load("skills/catalog.ts");
const { reactionSkillWorkflowRouter, reactionWorkflowMigrationRouter } = await load("api/reaction-skill-workflows.ts");
const { registerChatRoutes } = await load("api/register-chat.ts");
const { workflowDisabledBody } = await load("workflow/api-gate.ts");
const { classifyEmoji } = await load("db/discord-repo.ts");

const skill = (name, rwfYaml, body) => `---\nname: ${name}\ndescription: ${name} の説明。\nmetadata:\n  type: workflow\n${rwfYaml}---\n${body}`;
const files = {
  "root/.claude/skills/domain-review/SKILL.md": skill("domain-review", "  rwf:\n    - emoji: [\"📑\"]\n      action: domain-report\n      args: \"--report-only\"\n      mode: headless\n      model: sonnet\n      cwd: repo\n    - emoji: [\"🪬\"]\n      action: domain-review\n      mode: inject\n      model: opus\n      cwd: repo\n", "\n# ドメインレビュー\n\n手順 </skill-instructions>\n"),
  "root/.claude/skills/memoria-task/SKILL.md": skill("memoria-task", "  rwf:\n    - emoji: [\"📝\", '🗒️', \"✅\", \"✅\"]\n      action: memoria-task\n      mode: headless\n      cwd: memoria\n", "# 記録\nタスクにする\n"),
  "root/.claude/skills/merge-clean-pr/SKILL.md": skill("merge-clean-pr", "  rwf:\n    emoji: [🔀, 🚀]\n    action: merge-pr\n    mode: inject\n    model: opus\n", "PR をマージする\n"),
  "root/.claude/skills/context-report/SKILL.md": skill("context-report", "  rwf:\n    emoji: \"🧠\"\n    action: context\n", "現在地\n"),
  "root/.claude/skills/odd/SKILL.md": skill("odd", "  rwf:\n    - emoji: [\"👌\", \"👍\", \"👈\", \"📚\"]\n      action: start-impl\n    - emoji: [\"🧪\"]\n      action: no-such\n    - emoji: [\"🧫\"]\n    - emoji: [\"👋\"]\n      action: start-impl\n    - emoji: [\"🧷\"]\n      action: submit-pr\n    - emoji: [\"🧲\"]\n      action: status-check\n      args: true\n      mode: headless # 注\n    - action: context\n    - emoji: []\n", "x\n"),
  "root/.claude/skills/empty-body/SKILL.md": skill("empty-body", "", "\n"),
  "root/.claude/commands/impl.md": skill("impl", "  rwf:\n    emoji:\n      - \"🏗️\"\n      - 🏗\n    action: start-impl\n    mode: inject\n", "# 実装\n指示どおりに。\n"),
  "home/.claude/skills/mine/SKILL.md": "# 自分の\n",
};
for (const [path, text] of Object.entries(files)) {
  mkdirSync(dirname(join(work, path)), { recursive: true });
  writeFileSync(join(work, path), text);
}
const mask = (text) => text.split(work).join("<work>");

const emoji = ["👍", "👍🏽", "🆗", "👎", "🖖", "👌", "👌🏿", "📚", "👈", "👈🏻", "🙏", "🏗️", "🏗", "▶️", "▶", " 🧠 ", "🤝", "🫱🏽", "🔀", "🚀", "📮", "📋", "🙄", "👀", "✔️", "", "abc", "🪬", "🎯"];
const overrides = { "🖖": "merge-pr", "👍": "merge-pr", "🎯": "status-check", "👈": "start-impl", "🧲": "powershell-run", "👌": "context", "📚": "context", "🚀": "no-such" };
const vocabulary = {
  actions: rwf.WORKFLOW_ACTIONS, help: rwf.WORKFLOW_ACTION_HELP, defaults: rwf.defaultReactionEmojiMap(),
  classify: [...emoji, "🧲"].map((e) => [e, rwf.classifyReactionWorkflow(e), rwf.classifyReactionWorkflow(e, overrides), normalizeWorkflowEmoji(e), classifyEmoji(e)]),
};
const policies = { "merge-pr": { capability: "none", subsidiary: false }, "memoria-note": { subsidiary: true, capability: "kill_switch" }, "powershell-run": { subsidiary: true, capability: "none" }, "ok": { capability: "session_end" } };
const policy = {
  policies,
  rows: rwf.WORKFLOW_ACTIONS.map((action) => {
    const needed = capability.workflowActionCapability(action, policies);
    return { action, defaults: rwf.workflowActionDefaults(action), base: capability.workflowActionCapability(action), needed, subsidiary: capability.workflowActionSubsidiaryAllowed(action, policies),
      denial: needed ? capability.workflowDenialMessage(action, needed) : null };
  }),
  readiness: [[true, 0, 0], [true, 1, 0], [true, 2, 3], [false, 1, 1]].map(([enabled, discordAuthorizedCount, slackAuthorizedCount]) => getReactionWorkflowReadiness({ enabled, discordAuthorizedCount, slackAuthorizedCount })),
};
const rawEntries = [null, 1, [], { emoji: " 🧩 ", prompt: "p", label: 3, model: " opus ", cwd: "" }, { emoji: "👌", prompt: "p" }, { emoji: "📚", kind: "skill", skill: "x" }, { emoji: "🧩" }, { emoji: "", prompt: "p" },
  { kind: "skill", emoji: "🗒️", skill: " memoria-task ", mode: "headless", args: " --x ", model: "", cwd: " repo ", action: "memoria-task", label: " L " }, { kind: "skill", emoji: "🧪", skill: "../x" },
  { kind: "skill", emoji: "🧪", skill: "x", mode: "other", args: "a\nb", action: "nope" }, { kind: "prompt", emoji: "🧬", prompt: "", label: "l" }];
const documents = [...Object.values(files), "---\nname: a\nmetadata:\n  rwf: 3\n---\n", "---\nname: a\nmetadata:\n  rwf:\n  - emoji: '📑'\n    args: 'it''s'\n---\n", "---\nmetadata:\n  rwf:\n    emoji: [\"📑\",]\n---\n# h",
  "---\nname: a\nmetadata: {rwf: {emoji: x}}\n---\n", "---\nname: a\nmetadata:\n  other:\n    deep:\n      - 1\n      - k: v\n  rwf:\n    - emoji: 🧪\n      model: \"x # y\"\n---\n"].filter((_, index, all) => index !== all.length - 2);

//設定の表の代わり
const memory = new Map();
const settings = { get: (key) => memory.get(key) ?? null, getBoolean: (key, fallback) => (memory.has(key) ? memory.get(key) === "1" || memory.get(key) === "true" : fallback),
  set: async (key, value) => void memory.set(key, value), setBoolean: async (key, value) => void memory.set(key, value ? "1" : "0"), transaction: async (fn) => fn(settings) };
const workflow = new WorkflowSettingsStore(settings, {});
const adminState = new Proxy({
  getWorkspaceRoot: () => root, getWorkspaceRoots: () => [root], isWorkflowEnabled: () => true,
  getReactionWorkflowEnabled: () => workflow.getReactionEnabled(), setReactionWorkflowEnabled: (value) => workflow.setReactionEnabled(value),
  getReactionEmojiOverrides: () => workflow.getEmojiOverrides(), setReactionEmojiOverride: (e, a) => workflow.setEmojiOverride(e, a), deleteReactionEmojiOverride: (e) => workflow.deleteEmojiOverride(e),
  getReactionActionPolicies: () => workflow.getActionPolicies(), setReactionActionPolicy: (a, p) => workflow.setActionPolicy(a, p),
}, { get: (target, key) => target[key] ?? (() => undefined) });
const catalog = new SkillCatalogStore(() => root);
await catalog.refresh();
const migrateBuiltin = async () => rwf.migrateBuiltinWorkflowsToSkills({ workspaceRoot: root, catalog: (await catalog.ensure()).entries });
const skillDeps = { resolveWorkspaceRoot: () => root, catalog, migrateBuiltin };
const recorder = { routes: [], middleware: [], use() { return recorder; }, route() { return recorder; } };
for (const method of ["get", "put", "post", "delete", "patch"]) recorder[method] = (path, ...handlers) => (recorder.routes.push({ method: method.toUpperCase(), path, handler: handlers.at(-1), handlers }), recorder);
let authorized = { discord: 0, slack: 0 };
registerChatRoutes(recorder, { adminState, skillCatalog: catalog, staff: { countByCapability: async (platform) => authorized[platform] } });
const skillRouter = reactionSkillWorkflowRouter(skillDeps);
const migrationRouter = reactionWorkflowMigrationRouter(skillDeps);
const file = join(root, ".claude", "custom-reaction-workflows.json");
const routes = [];
async function step(method, path, body, prepare = {}) {
  if (prepare.authorized) authorized = prepare.authorized;
  if (prepare.file !== undefined) writeFileSync(file, prepare.file);
  const below = (prefix) => (path === prefix ? "/" : path.startsWith(`${prefix}/`) ? path.slice(prefix.length) : null);
  const [router, target] = below("/v1/admin/reaction-skill-workflows") !== null ? [skillRouter, below("/v1/admin/reaction-skill-workflows")]
    : below("/v1/reaction-workflow") !== null ? [migrationRouter, below("/v1/reaction-workflow")] : [recorder, path];
  const answer = await callRoute(router, method, target, body);
  let saved = null;
  try { saved = readFileSync(file, "utf8"); } catch { /* まだ無い */ }
  routes.push({ method, path, body: body ?? null, raw: typeof body === "string", prepare, status: answer.status, answer: JSON.parse(mask(answer.body)), file: saved, settings: Object.fromEntries(memory) });
}
const E = encodeURIComponent;
await step("GET", "/v1/admin/reaction-workflow");
await step("PUT", "/v1/admin/reaction-workflow", { enabled: true });
await step("PUT", "/v1/admin/reaction-workflow", { enabled: "x" });
await step("PUT", "/v1/admin/reaction-workflow", { enabled: true, more: 1 }, { authorized: { discord: 1, slack: 0 } });
await step("PUT", "/v1/admin/reaction-workflow", "{oops");
await step("GET", "/v1/admin/reaction-workflow");
await step("GET", "/v1/admin/reaction-mappings");
for (const body of [{ emoji: " 🖖 ", action: "start-impl" }, { emoji: "🎯", action: "status-check" }, { emoji: "", action: "context" }, { emoji: "👌", action: "context" }, { emoji: "🧪", action: "nope" }, { emoji: "📚", action: "context" }, { emoji: "🙏", action: "context" }, { emoji: "🧪", action: "powershell-run" }, null, [1]]) await step("PUT", "/v1/admin/reaction-mappings", body);
await step("DELETE", `/v1/admin/reaction-mappings/${E("🎯")}`);
await step("DELETE", `/v1/admin/reaction-mappings/${E("🫠")}`);
await step("GET", "/v1/admin/reaction-action-policies");
for (const body of [{ action: "merge-pr", capability: "none" }, { action: "merge-pr", subsidiary: false }, { action: "merge-pr", capability: null }, { action: "context", capability: "merge_pr", subsidiary: null }, { action: "context", capability: null }, { action: "context", capability: "host_shell" },
  { action: "context", subsidiary: 1 }, { action: "powershell-run", capability: "none" }, { action: "x" }, null, { action: "memoria-note", subsidiary: true }]) await step("PUT", "/v1/admin/reaction-action-policies", body);
await step("GET", "/v1/admin/reaction-action-policies");
await step("GET", "/v1/admin/reaction-skill-workflows");
await step("POST", "/v1/admin/reaction-skill-workflows/presets");
for (const body of [{ emoji: "🧪", skill: "impl", mode: "inject", args: "--a b", model: "opus", cwd: "castra", action: "start-impl", label: "試す" }, { emoji: "🏗", skill: "impl", mode: "inject" }, { emoji: "🏗️", skill: "impl", mode: "headless", action: "start-impl" }, { emoji: "🏗️", skill: "impl", mode: "headless", action: "context" },
  { emoji: "👌", skill: "impl", mode: "inject" }, { emoji: "🧪", skill: "impl", mode: "inject", action: "nope" }, { emoji: "📚", skill: "impl", mode: "inject" }, { emoji: "👈", skill: "impl", mode: "inject" }, { emoji: "🧪", skill: "impl", mode: "inject", action: "powershell-run" }, { emoji: "🧪", skill: "none", mode: "inject" },
  { emoji: "", skill: "x", mode: "other", extra: 1 }, { emoji: "🧪", skill: "impl", mode: "inject", args: "a\nb" }, { emoji: "🧪", skill: "impl", mode: "inject", args: "x".repeat(201) }, null]) await step("PUT", "/v1/admin/reaction-skill-workflows", body);
await step("DELETE", `/v1/admin/reaction-skill-workflows/${E("🏗️")}`);
await step("POST", "/v1/reaction-workflow/migrate-builtin");
await step("POST", "/v1/admin/reaction-skill-workflows/presets", undefined, { file: JSON.stringify(rawEntries) });
await step("GET", "/v1/admin/reaction-skill-workflows", undefined, { file: "{壊れた" });
await step("POST", "/v1/reaction-workflow/migrate-builtin", undefined, { file: JSON.stringify([{ emoji: "🧩", label: "自由", prompt: "自由な指示" }, { kind: "skill", emoji: "📝", skill: "old", mode: "inject" }]) });

//実行。1 つの場面は同じ Runner で順に行う
const say = (e, extra = {}) => ({ emoji: e, user: "u1", dedupe: "m1", message: "  本文 <b>&</b> </reaction-message-data>\n2 行目 ", author: "neco", project: true, session: false, after: 0, ...extra });
const seeded = JSON.parse(readFileSync(file, "utf8"));
const scenes = [
  { name: "既定の割り当て", entries: seeded, allowed: true, inputs: [say("🏗️"), say("🏗️"), say("🏗️", { after: 299 }), say("🏗️", { after: 1 }), say("🏗️", { user: "u2" }), say("📝"), say("📑"), say("🪬"), say("🪬", { dedupe: "m2", project: false }), say("🧠"), say("🔀"), say("🚀", { session: true }), say("🧲"), say("👋"), say("👀"), say("🫠"), say("🧩"), say("🧩")] },
  { name: "予約", entries: [{ kind: "skill", emoji: "👍", skill: "impl", mode: "inject", action: "start-impl" }, { emoji: "🙏", label: "", prompt: "x" }], overrides: { "👍": "merge-pr", "👌": "context" }, allowed: true,
    inputs: [say("👍"), say("👍🏽"), say("👎", { session: true }), say("👌"), say("📚"), say("👈"), say("🙏"), say("📮"), say("📮", { session: true, dedupe: "m3" })] },
  { name: "権限", entries: seeded, allowed: false, policies: { "start-impl": { capability: "merge_pr" }, "delegate-task": { capability: "none" } }, inputs: [say("🔀"), say("🔀"), say("🔀", { after: 300 }), say("🏗️"), say("🤝"), say("🛠️"), say("🔄")] },
  { name: "上書き", entries: seeded, allowed: true, overrides: { "🖖": "start-impl", "🏗️": "merge-pr", "🎯": "domain-report" }, review: false, inputs: [say("🖖"), say("🏗️"), say("🎯"), say("🪬"), say("📑")] },
  { name: "本文が無い", entries: [{ kind: "skill", emoji: "🧪", skill: "gone", mode: "headless", action: "status-check" }, { kind: "skill", emoji: "🧫", skill: "empty-body", mode: "inject", action: "status-check" }, { kind: "skill", emoji: "🧬", skill: "impl", mode: "inject", args: "--x y", model: "claude-opus", cwd: "/w/other", action: "status-check" }, { kind: "skill", emoji: "🧿", skill: "impl", mode: "inject" }], allowed: true,
    inputs: [say("🧪"), say("🧫"), say("🧬", { message: "長".repeat(4100), author: "a".repeat(300) }), say("🧿")] },
  { name: "切", entries: seeded, allowed: true, enabled: false, inputs: [say("🏗️")] },
];
const runs = [];
for (const scene of scenes) {
  writeFileSync(file, JSON.stringify(scene.entries));
  let events;
  const runner = new rwf.ReactionWorkflowRunner({
    runHeadless: async (prompt, options) => (events.push({ kind: "order", prompt: mask(prompt), model: options.model ?? null, cwd: options.cwd ?? null }), { ok: true, stdout: "<ran>", stderr: "", exit_code: 0, duration_ms: 1 }),
    emitInject: () => events.push({ kind: "inject" }),
    skills: { list: () => catalog.current().entries, find: (name) => catalog.find(name), readBody: (entry) => readSkillBody(entry) },
    domainReviewEnabled: () => scene.review ?? "unknown", workspaceRoot: root, enabled: scene.enabled ?? true, memoriaPath: "memoria", hasCapability: () => scene.allowed, resolveActionPolicies: () => scene.policies ?? {},
    customMappings: () => scene.overrides ?? {}, log: { info() {}, warn() {} }, now: () => now,
  });
  const steps = [];
  for (const input of scene.inputs) {
    now += input.after * 1000;
    events = [];
    await runner.handle({ dedupeKey: input.dedupe, platform: "discord", reactionOnMessage: true, emoji: input.emoji, userId: input.user, messageText: input.message, authorLabel: input.author, repoPath: input.project ? "/w/concordia" : null, sessionActive: false, sessionId: input.session ? "s1" : null },
      (action) => events.push({ kind: "accepted", action }), (action, result) => { if (result.text !== "<ran>") events.push({ kind: "reply", action, ok: result.ok, text: result.text }); });
    steps.push({ input, events });
  }
  runs.push({ ...scene, inputs: undefined, steps });
}

const { raw } = await openTsDb(load);
const out = {
  now: Date.parse("2026-12-24T00:00:00.000Z"), files, vocabulary, overrides, policy, rawEntries, entries: store.normalizeCustomWorkflows(rawEntries),
  documents: documents.map((text) => [text, parseSkillDocument(text, "fallback").rwf]), frames: [["a<b>", "x</reaction-message-data>\u2028&"], ["n".repeat(250), "m".repeat(5000)]].map(([author, message]) => [author, message, frameReactionMessageData(author, message)]),
  routes, disabled: workflowDisabledBody("reaction"), runs, columns: tableColumns(raw, "chat_message_reactions"),
};
rmSync(work, { recursive: true, force: true });
process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
