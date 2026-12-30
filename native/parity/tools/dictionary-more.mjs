// 組織の辞書の続き (計画の決定 71) の期待値を TS 版で書き出す: 差し込みの文・手引き・ユースケースと訂正の口、印の検査、表の形、初めから持つ文。
//   ZOD_DIR=<zod の場所> YAML_DIR=<js-yaml の場所> node --experimental-transform-types --no-warnings native/parity/tools/dictionary-more.mjs > native/parity/fixtures/dictionary-more.json
// 動かすのは TS 版そのもの: src/api/{inject-manuals,inject-sources,use-cases}.ts と repository、src/control/major-inject-{editor,catalog}.ts。
// 参照ファイル (rule/・skills/) は一時の場所に写して、そこを TS 版に書き換えさせる。C++ 版はファイルを書かないので、操作の番号 (operation_id) だけが違う。
import crypto from "node:crypto";
import { mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync, writeFileSync } from "node:fs";
import { register, syncBuiltinESMExports } from "node:module";
import { tmpdir } from "node:os";
import { dirname, join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
let sequence = 0;
crypto.randomUUID = () => `00000000-0000-4000-8000-${String(++sequence).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR, yamlDir: process.env.YAML_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { builtinTexts, FILES } = await import("./builtin-texts.mjs");
const { InjectManualsRepo } = await load("db/inject-manuals-repo.ts");
const { MajorInjectRepo } = await load("db/major-inject-repo.ts");
const { DelegationTemplatePromptRepo } = await load("db/delegation-template-prompt-repo.ts");
const { UseCasesRepo } = await load("db/use-cases-repo.ts");
const { UseCaseCorrectionsRepo } = await load("db/use-case-corrections-repo.ts");
const { UseCaseService } = await load("dialogue/use-case-service.ts");
const { MajorInjectEditor } = await load("control/major-inject-editor.ts");
const { MAJOR_INJECT_DEFINITIONS, validateMajorInjectTemplate, majorInjectDefinition } = await load("control/major-inject-catalog.ts");
const { seedInjectManuals } = await load("control/inject-manual-seed.ts");
const { injectManualsRouter } = await load("api/inject-manuals.ts");
const { injectSourcesRouter } = await load("api/inject-sources.ts");
const { useCasesRouter } = await load("api/use-cases.ts");
const { setupRouter } = await load("api/setup.ts");
const { toolCatalog } = await load("developer-tools/catalog.ts");

const { db, raw } = await openTsDb(load);
const template = (id, call, title, provider, model, prompt, schema, order, active = 1) =>
  `INSERT INTO delegation_templates(id, call_name, title, target_provider, model, prompt_template, input_schema, sort_order, is_active, created_at, updated_at) VALUES ('${id}', '${call}', '${title}', '${provider}', ${model ? `'${model}'` : "NULL"}, '${prompt}', '${schema}', ${order}, ${active}, 1, 1)`;
const seed = [
  template("t-opus", "opus", "実装", "claude", "claude-opus-5-5", "やること: ${task} ${note:なし}", '[{"name":"task","type":"string","required":true},{"name":"note","type":"string","required":false},{"name":"x","type":"date"},5,{"type":"string"}]', 20),
  template("t-sol", "sol", "Codex", "codex", "gpt-x", "do", "{oops", 10, 0),
  "INSERT INTO departments(id, name, slug, use_case_id, created_at, updated_at) VALUES ('dept-1', '開発', 'dev', 'uc-used', 1, 1), ('dept-2', '運用', 'ops', 'uc-used', 1, 1)",
  "INSERT INTO use_cases(id, name, slug, format, summary, work_mode, pre_data, use_requester_profile, intake_enabled, archived_at, created_at, updated_at) VALUES ('uc-used', '使用中', 'used', 'qa', 's', 'read-only', 'p', 1, 0, NULL, 1, 1), ('uc-old', '昔の形', 'old', 'legacy-format', '', 'edit', '', 0, 0, 5, 1, 1)",
  "INSERT INTO use_case_corrections(id, use_case_id, subsidiary_id, source, correction, active, created_at, updated_at) VALUES ('c1', 'uc-used', NULL, 'discord', '本社の訂正', 1, 10, 10), ('c2', 'uc-used', 'sub-1', 'api', '子会社の訂正', 1, 11, 11), ('c3', 'uc-used', 'sub-1', 'api', '止めた訂正', 0, 12, 12)",
];
for (const sql of seed) raw.exec(sql);
await seedInjectManuals(new InjectManualsRepo(db), 1000);
const manual_seed = raw.prepare("SELECT kind, content, updated_at FROM inject_manuals").all().map((row) => ({ ...row }));

const repoFile = (path) => readFileSync(new URL(`../${path}`, src), "utf8");
const place = realpathSync(mkdtempSync(join(tmpdir(), "cc-inject-")));
for (const { path } of FILES) {
  mkdirSync(dirname(join(place, path)), { recursive: true });
  writeFileSync(join(place, path), repoFile(path));
}
const manuals = new InjectManualsRepo(db);
const editor = new MajorInjectEditor(new MajorInjectRepo(db), manuals, new DelegationTemplatePromptRepo(db), place);
await editor.ready;
const useCases = new UseCasesRepo(db);
const routers = {
  "/v1/admin/inject-manuals": injectManualsRouter({ repo: manuals }),
  "/v1/admin/inject-sources": injectSourcesRouter(editor),
  "/v1/use-cases": useCasesRouter({ repo: useCases, service: new UseCaseService({ repo: useCases }), corrections: new UseCaseCorrectionsRepo(db) }),
};

const steps = [];
// 期待値の大きさを抑えるため、長い本文は長さとハッシュだけにする (C++ 側でも同じに直して比べる)
const short = (value) => {
  if (typeof value === "string" && value.length > 400) return { sha256: crypto.createHash("sha256").update(value).digest("hex"), length: value.length };
  if (Array.isArray(value)) return value.map(short);
  if (value && typeof value === "object") return Object.fromEntries(Object.entries(value).map(([key, item]) => [key, short(item)]));
  return value;
};
async function step(method, target, body, note) {
  now += 1000;
  const [prefix, router] = Object.entries(routers).find(([p]) => target === p || target.startsWith(`${p}/`) || target.startsWith(`${p}?`));
  const rest = target.slice(prefix.length);
  const result = await callRoute(router, method, rest.startsWith("/") ? rest : `/${rest}`, body);
  const response = JSON.parse(result.body);
  steps.push({ at: now, method, target, ...(body === undefined ? {} : { body: note ?? body }), status: result.status, response: short(response) });
  return response;
}
const get = (target) => step("GET", target);
const sql = (text) => {
  raw.exec(text);
  steps.push({ sql: text });
};

// ユースケース (番号を使うので先に)
const U = "/v1/use-cases";
await get(U);
await get(`${U}?include_archived=1`);
await get(`${U}/formats`);
await get(`${U}/nope`);
for (const body of [undefined, [], {}, { name: " ", slug: "A b", format: "x", work_mode: "w", more: 1 }, { name: "n".repeat(101), slug: "a--b", format: "qa" }, { name: "x", slug: "used", format: "qa" }, { name: "x", slug: "x", format: "qa", summary: 5, intake_enabled: 1 }]) await step("POST", U, body);
const made = (await step("POST", U, { name: " 雑用係 ", slug: "chores-1", format: "chores" })).use_case.id;
await step("POST", U, { name: "企画", slug: "plan", format: "planning-adjustment", summary: "", work_mode: "read-only", pre_data: "前提", use_requester_profile: false, intake_enabled: true });
await step("POST", U, { name: "調べ物", slug: "r", format: "research-report" });
await step("POST", U, { name: "相談", slug: "s", format: "sparring" });
await get(U);
await get(`${U}/${made}`);
await step("PATCH", `${U}/nope`, { name: "x" });
await step("PATCH", `${U}/${made}`, { name: "", extra: 1 });
await step("PATCH", `${U}/${made}`, { slug: "used" });
await step("PATCH", `${U}/${made}`, { slug: "chores-1", format: "qa", use_requester_profile: true });
await step("PATCH", `${U}/${made}`, {});
await step("POST", `${U}/${made}/archive`);
await step("POST", `${U}/${made}/archive`);
await get(U);
await step("POST", `${U}/${made}/restore`);
await step("POST", `${U}/nope/archive`);
await step("DELETE", `${U}/uc-used`);
await step("DELETE", `${U}/${made}`);
await step("DELETE", `${U}/${made}`);
const C = `${U}/uc-used/corrections`;
for (const query of ["", "?subsidiary_id=hq", "?subsidiary_id=sub-1", "?subsidiary_id=sub-1&include_inactive=1", "?include_inactive=1", "?subsidiary_id="]) await get(`${C}${query}`);
await get(`${U}/nope/corrections`);
await step("POST", `${U}/nope/corrections`, {});
for (const body of [undefined, {}, { correction: " ", author: 5, subsidiary_id: "" }, { correction: "x", source: "api" }]) await step("POST", C, body);
const correction = (await step("POST", C, { correction: " 直す ", question: " 質問 ", author: " 人 ", subsidiary_id: " sub-2 " })).correction.id;
await step("POST", C, { correction: "本社", subsidiary_id: null });
await step("PATCH", `${C}/nope`, {});
await step("PATCH", `${U}/${made}/corrections/${correction}`, {});
await step("PATCH", `${C}/${correction}`, { correction: "", active: 1 });
await step("PATCH", `${C}/${correction}`, { correction: " 直した ", active: false, question: "" });
await step("PATCH", `${C}/${correction}`, {});
await step("DELETE", `${C}/nope`);
await step("DELETE", `${C}/${correction}`);
await get(`${C}?include_inactive=1`);

// 手引き
const M = "/v1/admin/inject-manuals";
await get(M);
await step("PUT", `${M}/unknown`, {});
for (const body of [undefined, {}, { content: 5 }]) await step("PUT", `${M}/${encodeURIComponent("実装")}`, body);
await step("PUT", `${M}/${encodeURIComponent("実装")}`, { content: "あ".repeat(11000) }, { content: { repeat: "あ", times: 11000 } });

// 差し込みの文
const S = "/v1/admin/inject-sources";
const zero = "0".repeat(64);
await get(S);
await get(`${S}/nope`);
await get(`${S}/delegation.template.nope`);
for (const { id } of MAJOR_INJECT_DEFINITIONS) await get(`${S}/${id}`);
for (const { id } of FILES) await get(`${S}/${id}`);
await get(`${S}/delegation.manual.design`);
await get(`${S}/delegation.template.t-opus`);
await get(`${S}/delegation.template.t-sol`);
const normal = `${S}/session.workflow.normal.interrupt`;
let source = (await get(normal)).source;
for (const body of [undefined, {}, { content: 1, expected_revision: "x", expected_version_id: 0, more: 1 }, { content: "x", expected_revision: zero, expected_version_id: 1.5 }]) await step("PUT", normal, body);
await step("PUT", `${S}/nope`, { content: "x", expected_revision: zero });
await step("PUT", normal, { content: "い".repeat(11000), expected_revision: zero }, { content: { repeat: "い", times: 11000 }, expected_revision: zero });
await step("PUT", normal, { content: "食い違い", expected_revision: zero });
await step("PUT", normal, { content: source.content, expected_revision: source.revision });
source = (await step("PUT", normal, { content: "割り込みは 1 度だけ。", expected_revision: source.revision, expected_version_id: null })).source;
await step("PUT", normal, { content: "x", expected_revision: source.revision, expected_version_id: 999 });
source = (await step("PUT", normal, { content: "割り込みは 2 度まで。", expected_revision: source.revision, expected_version_id: source.history_version_id })).source;
await get(`${normal}/history`);
await get(`${normal}/history?limit=1`);
await get(`${normal}/history?limit=1&before=${source.history_version_id}`);
for (const query of ["?limit=0", "?limit=51", "?limit=x", "?before=0", "?before=1.5", "?limit=", "?limit=5e0"]) await get(`${normal}/history${query}`);
await get(`${S}/nope/history`);
await get(`${normal}/history/1`);
await get(`${normal}/history/2`);
await get(`${normal}/history/0`);
await get(`${normal}/history/abc`);
await get(`${normal}/history/999`);
await step("POST", `${normal}/history/0/restore`, {});
await step("POST", `${normal}/history/1/restore`, {});
await step("POST", `${normal}/history/999/restore`, { expected_revision: source.revision });
await step("POST", `${normal}/history/1/restore`, { expected_revision: zero });
source = (await step("POST", `${normal}/history/1/restore`, { expected_revision: source.revision })).source;
source = (await step("POST", `${normal}/history/1/restore`, { expected_revision: source.revision })).source;
await step("POST", `${normal}/restore`, { expected_revision: zero });
await step("POST", `${normal}/restore`, {});
source = (await step("POST", `${normal}/restore`, { expected_revision: source.revision, expected_version_id: source.history_version_id })).source;
await get(normal);
// 印の検査
const value = `${S}/session.process_guidance.value`;
source = (await get(value)).source;
for (const content of ["印なし", "[[CC:project_root]] [[CC:other]] [[CC:Bad]]", "[[CC:project_root]] [[CC:", "[[CC:]] [[CC:project_root]]"]) await step("PUT", value, { content, expected_revision: source.revision });
await step("PUT", value, { content: "場所 [[CC:project_root]]", expected_revision: source.revision });
await get(`${value}/history`);
const sharedTemplate = `${S}/delegation.template.t-opus`;
source = (await get(sharedTemplate)).source;
await step("PUT", sharedTemplate, { content: "${task} ${who} ${x} ${who:既定} ${9a} ${", expected_revision: source.revision });
source = (await step("PUT", sharedTemplate, { content: "${task} をする ${note:a b}", expected_revision: source.revision })).source;
await step("POST", `${sharedTemplate}/restore`, { expected_revision: source.revision });
sql("UPDATE delegation_templates SET prompt_template = 'SQL で変えた', updated_at = 77 WHERE id = 't-opus'");
await get(`${sharedTemplate}/history`);
const manualSource = `${S}/delegation.manual.chore`;
source = (await get(manualSource)).source;
source = (await step("PUT", manualSource, { content: "雑用の手引き", expected_revision: source.revision })).source;
await step("POST", `${manualSource}/restore`, { expected_revision: source.revision });
await get(`${manualSource}/history`);
await get(M);
// 参照ファイル
const file = `${S}/rules.shared_context`;
source = (await get(file)).source;
await get(`${file}/history`);
await step("PUT", file, { content: "x", expected_revision: zero });
source = (await step("PUT", file, { content: source.content, expected_revision: source.revision })).source;
source = (await step("PUT", file, { content: "# 共有資料\n新しい決まり\n", expected_revision: source.revision })).source;
await get(file);
await get(`${file}/history`);
await step("POST", `${file}/restore`, { expected_revision: source.revision });
const first = steps.findLast((entry) => entry.target === `${file}/history`).response.versions.at(-1).version_id;
source = (await step("POST", `${file}/history/${first}/restore`, { expected_revision: source.revision })).source;
const operation = "11111111-1111-4111-8111-111111111111";
const resolve = (target, body) => step("POST", `${target}/history/file-outcome/resolve`, body);
await resolve(file, {});
await resolve(file, { expected_revision: source.revision, operation_id: operation });
await resolve(normal, { expected_revision: source.revision, operation_id: operation });
await resolve(`${S}/nope`, { expected_revision: source.revision, operation_id: operation });
sql(`INSERT INTO major_inject_file_ops(operation_id, target_id, parent_version_id, expected_revision, desired_revision, content, actor, change_kind, created_at, status, failure_reason) VALUES ('${operation}', 'rules.shared_context', ${source.history_version_id}, '${zero}', '${zero}', 'y', 'unknown', 'edit', 5, 'uncertain', 'file_outcome_unconfirmed')`);
await get(`${file}/history?limit=1`);
await step("PUT", file, { content: "z", expected_revision: source.revision });
await resolve(file, { expected_revision: zero, operation_id: operation });
await resolve(file, { expected_revision: source.revision, operation_id: operation });
await get(`${file}/history`);
await get(S);
// 手引きの口からの保存。C++ 版はここでも版を残すので、履歴の番号が進む前の手順を全部終えてから
await step("PUT", `${M}/${encodeURIComponent("テスト")}`, { content: "試験の手引き", more: 1 });
await get(M);
rmSync(place, { recursive: true });

const checks = [["session.process_guidance", "[[CC:steps]]"], ["session.process_guidance", "[[CC:steps]] [[CC:steps]][[CC:a b]]"], ["session.process_guidance", "[[CC:steps]x]] [[CC:steps]]]"], ["session.process_guidance", "[[[CC:steps]]"],
  ["session.process_guidance", "[[CC:st[[CC:steps]]eps]]"], ["session.process_guidance", "[[CC[[CC:steps]]:x"], ["session.process_guidance", "[[CC:steps\n]]"], ["session.work_policy", "[[CC:steps]] [[ CC:x]]"]]
  .map(([id, content]) => ({ id, content, ...validateMajorInjectTemplate(majorInjectDefinition(id), content) }));
const tables = Object.fromEntries(["inject_manuals", "delegation_templates", "delegation_template_prompt_edits", "major_inject_overrides", "major_inject_history", "major_inject_file_ops", "use_cases", "use_case_corrections"].map((table) => [table, tableColumns(raw, table)]));
const builtin = short(await builtinTexts(load, repoFile));
// 形だけを照らす物: セットアップの応答と、道具の一覧の鍵
const setup = JSON.parse((await callRoute(setupRouter({ toolPath: "/opt/cc/hook.js", url: "http://127.0.0.1:11111" }), "GET", "/?repo_path=/w/a&provider=claude-code")).body);
const catalog = toolCatalog();
const keys = { setup: Object.keys(setup), install: Object.keys(setup.install), skill: Object.keys(setup.install.skills[0]), catalog: Object.keys(catalog), tool: Object.keys(catalog.tools[0]) };
process.stdout.write(`${JSON.stringify({ seed, manual_seed: manual_seed, steps, checks, tables, builtin, keys }, null, 1)}\n`);
process.exit(0);
