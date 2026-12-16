// P7a の突き合わせの期待値を TS 版で書き出す (計画の §3、決定 37)。
//   node --experimental-transform-types --no-warnings native/parity/tools/project_codes.mjs > native/parity/fixtures/project_codes.json
// パッケージは入れない。node_modules に要るもの (hono・zod・discord.js など) は ts-loader.mjs の代わりで通し、
// DB は node:sqlite に better-sqlite3 と同じ形の薄い口をかぶせて、TS 版の移行 (src/db/schema.ts の MIGRATIONS) をすべて当てる。
// 動かすのは TS 版そのもの: ProjectCodesRepo・projectCodesRouter の GET・/projects と /project-code list・純関数。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";

register("./ts-loader.mjs", import.meta.url);

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

const schema = await load("db/schema.ts");
const { ProjectCodesRepo } = await load("db/project-codes-repo.ts");
const { renamedFromByCode } = await load("db/project-code-renames.ts");
const { projectCodesRouter } = await load("api/project-codes.ts");
const { ownerRepoFromOrigin } = await load("api/project-revisor-record.ts");
const { toNotificationPreferenceView } = await load("api/project-notification-preferences.ts");
const { clipProjectCodeList } = await load("discord/project-code-view.ts");
const { caseCollisionWarnings } = await load("projects/project-code-case.ts");
const { createProjectResolver } = await load("projects/project-resolver.ts");
const { resolveServicePort } = await load("excubitor/service-port.ts");
const { revisorFallbackCandidates } = await load("pr/revisor-endpoint.ts");
const projectsCommand = (await load("discord/commands/projects.ts")).default;
const projectCodeCommand = (await load("discord/commands/project-code.ts")).default;

// better-sqlite3 と同じ呼び方 (prepare / exec / pragma / transaction) を node:sqlite で
function betterSqlite(raw) {
  return {
    prepare: (sql) => {
      const stmt = raw.prepare(sql);
      return { all: (...p) => stmt.all(...p), get: (...p) => stmt.get(...p), run: (...p) => stmt.run(...p) };
    },
    exec: (sql) => raw.exec(sql),
    pragma: (text) => raw.exec(`PRAGMA ${text}`),
    transaction: (fn) => {
      const run = (begin) => (...args) => {
        raw.exec(begin);
        try { const r = fn(...args); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
      };
      const tx = run("BEGIN");
      tx.immediate = run("BEGIN IMMEDIATE");
      tx.deferred = run("BEGIN DEFERRED");
      tx.exclusive = run("BEGIN EXCLUSIVE");
      return tx;
    },
  };
}

// ProjectCodesRepo の読む口 (DbQueryable)
function port(raw) {
  return {
    kind: "sqlite",
    query: async (sql, params = []) => raw.prepare(sql).all(...params),
    exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
  };
}

const raw = new DatabaseSync(":memory:");
schema.applyMigrations(betterSqlite(raw));

const tableInfo = (table) => raw.prepare(`PRAGMA table_info(${table})`).all().map((c) => ({ ...c }));
const createSql = (table) => raw.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?").get(table).sql;

const repo = new ProjectCodesRepo(port(raw));
await repo.ready;
const router = projectCodesRouter({ repo, resolveWorkspaceRoots: () => [] });

// Hono の代わりに口を選んで呼ぶ (GET の "/"・"/admin"・"/:code/origin" だけ)
async function get(path) {
  const rest = path.slice("/v1/project-codes".length);
  let route;
  let params = {};
  for (const r of router.routes.filter((r) => r.method === "GET")) {
    if (r.path === "/" && rest === "") { route = r; break; }
    if (r.path === "/admin" && rest === "/admin") { route = r; break; }
    const m = /^\/([^/]+)\/origin$/.exec(rest);
    if (r.path === "/:code/origin" && m) {
      let code = m[1];
      try { code = decodeURIComponent(code); } catch { /* Hono と同じく戻せなければそのまま */ }
      route = r;
      params = { code };
      break;
    }
  }
  if (!route) throw new Error(`no route for ${path}`);
  const c = {
    req: { param: (name) => params[name] },
    json: (body, status = 200) => ({ status, body: JSON.stringify(body) }),
  };
  return route.handler(c);
}

// TS 版の Discord のコマンドを動かす。callConcordia の fetch は上の get へ回す
globalThis.fetch = async (url) => {
  const { status, body } = await get(new URL(url).pathname);
  return new Response(body, { status, headers: { "content-type": "application/json" } });
};
async function runCommand(command, subcommand) {
  let reply = null;
  const interaction = {
    options: { getSubcommand: () => subcommand },
    reply: async (payload) => { reply = payload; },
  };
  await command.execute(interaction, { concordiaUrl: "http://127.0.0.1:1" });
  const out = {};
  if (reply.content !== undefined) out.content = reply.content;
  if (reply.embeds) out.embeds = reply.embeds.map((e) => e.toJSON());
  out.ephemeral = reply.ephemeral === true;
  return out;
}

async function snapshot(originPaths, lists = true) {
  const http = [];
  for (const path of [...(lists ? ["/v1/project-codes", "/v1/project-codes/admin"] : []), ...originPaths]) {
    const { status, body } = await get(path);
    http.push({ path, status, body });
  }
  return {
    http,
    discord: {
      projects: await runCommand(projectsCommand, undefined),
      project_code_list: await runCommand(projectCodeCommand, "list"),
    },
  };
}

const COLUMNS = [
  "code", "project", "repo_path", "repo_origin", "added_by", "created_at", "updated_at", "github_issue_workflow", "domain_review",
  "ddd_enabled", "contract_enabled", "tests_required", "ontime_tests_required", "deploy_notify", "revisor_workflow",
  "deploy_notification", "release_notification", "conflux_flow", "public_issues",
];
function insertRows(rows) {
  for (const row of rows) {
    const names = COLUMNS.filter((name) => row[name] !== undefined);
    raw.prepare(`INSERT INTO project_codes(${names.join(", ")}) VALUES (${names.map(() => "?").join(", ")})`)
      .run(...names.map((name) => row[name]));
  }
}
function insertRenames(renames) {
  for (const r of renames) {
    raw.prepare("INSERT INTO project_code_renames(from_code, to_code, renamed_at) VALUES (?, ?, ?)").run(r.from_code, r.to_code, r.renamed_at);
  }
}

const base = (code, project, repoPath, extra = {}) => ({
  code, project, repo_path: repoPath, repo_origin: null, added_by: "test", created_at: 1000, updated_at: 2000, ...extra,
});

// 1. 空の登録簿
const empty = await snapshot(["/v1/project-codes/Cc/origin"]);

// 2. 端の値を集めた登録簿
const rows = [
  base("Cc", "Concordia", "E:/Document/Ars/Concordia", {
    repo_origin: "https://github.com/LUDIARS/Concordia.git", added_by: "discord:1", created_at: 1700000000000, updated_at: 1700000000123,
    domain_review: 1, ddd_enabled: 1, tests_required: 1, conflux_flow: 1, github_issue_workflow: 1, public_issues: 1,
    deploy_notify: JSON.stringify([
      { kind: "discord", target: "123", extra: 1 }, { kind: "email", target: "x" }, { kind: "slack", target: 5 }, "str", null,
      { target: "t", kind: "cc-channel" }, [1], { kind: "slack", target: "" },
    ]),
    deploy_notification: JSON.stringify({ enabled: true, hq: false, subsidiary_scope: "selected", subsidiary_ids: [" a ", "b", "a", "", "  ", "c\u3000"] }),
    revisor_workflow: "github",
  }),
  base("Li", "Lictor", "E:\\Document\\Ars\\Lictor\\", {
    repo_origin: "git@github.com:LUDIARS/Lictor.git", domain_review: 2, github_issue_workflow: 2, contract_enabled: 1, ontime_tests_required: 1,
    deploy_notify: "not json",
    deploy_notification: JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "all", subsidiary_ids: ["x"] }),
    release_notification: "broken",
  }),
  base("Ar", "Ars", "E:/Document/Ars", {
    deploy_notify: JSON.stringify({ kind: "discord", target: "x" }),
    deploy_notification: JSON.stringify({ enabled: "yes", hq: true, subsidiary_scope: "all", subsidiary_ids: [] }),
    release_notification: JSON.stringify({ enabled: false, hq: true, subsidiary_scope: "none", subsidiary_ids: [1] }),
    revisor_workflow: "revisor",
  }),
  base("LP", "Ludellus-Praeforma", "C:/repos/LP", {
    repo_origin: "https://user:pw@github.com/LUDIARS/LP",
    deploy_notification: JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "weird", subsidiary_ids: [] }),
    release_notification: "null",
    deploy_notify: "null",
  }),
  base("LwP", "Old-Praeforma", "C:/repos/Old", {
    repo_origin: "  https://github.com/LUDIARS/Old  ",
    release_notification: JSON.stringify({ enabled: true, hq: false, subsidiary_scope: "operating", subsidiary_ids: ["kept?"], extra: 1 }),
    deploy_notification: "",
  }),
  base("Ab-1", "日本語プロジェクト", "D:/作業/日本語", { repo_origin: "https://github.com/x/y/z", deploy_notify: "[]" }),
  base("LD", "Ludus", "C:/repos/Ludus", { repo_origin: "HTTPS://GITHUB.COM/a.b/c-d.GIT/" }),
  base("Ld", "Ludens", "C:/repos/Ludens", { repo_origin: "https://github.com/owner/.git" }),
  base("ld", "ludo_x", "C:/repos/ludo", { repo_origin: "http://github.com/o/r.git.git", domain_review: 1 }),
];
const renames = [
  { from_code: "Cy", to_code: "Cx", renamed_at: 5 },
  { from_code: "Cx", to_code: "Cc", renamed_at: 10 },
  { from_code: "LwP", to_code: "LP", renamed_at: 20 },
  { from_code: "Li", to_code: "Lx", renamed_at: 30 },
  { from_code: "Lx", to_code: "Li", renamed_at: 31 },
  { from_code: "Q1", to_code: "Ar", renamed_at: 40 },
  { from_code: "Q2", to_code: "Ar", renamed_at: 40 },
  { from_code: "Gone", to_code: "Nowhere", renamed_at: 50 },
];
insertRows(rows);
insertRenames(renames);
await repo.refresh();
const populated = await snapshot([
  "/v1/project-codes/Cc/origin", "/v1/project-codes/LP/origin", "/v1/project-codes/LwP/origin", "/v1/project-codes/Ab-1/origin",
  "/v1/project-codes/Ar/origin", "/v1/project-codes/Li/origin", "/v1/project-codes/LD/origin", "/v1/project-codes/Ld/origin",
  "/v1/project-codes/ld/origin", "/v1/project-codes/cc/origin", "/v1/project-codes/Zz/origin", "/v1/project-codes/1abc/origin",
  "/v1/project-codes/a_b/origin", "/v1/project-codes/%43c/origin", "/v1/project-codes/a%2Fb/origin", "/v1/project-codes/admin/origin",
  "/v1/project-codes/%E3%81%82/origin", `/v1/project-codes/A${"b".repeat(31)}/origin`, `/v1/project-codes/A${"b".repeat(32)}/origin`,
  "/v1/project-codes/%ZZ/origin", "/v1/project-codes/-a/origin",
]);

// 作業ディレクトリと origin からの引き当て (別の機能が使う読み取り)
const lookups = {
  by_repo_path: [
    "E:/Document/Ars/Concordia", "e:\\document\\ars\\concordia\\", "E:/Document/Ars/Concordia/src/x", "E:/Document/Ars/Concordia-feat",
    "E:/Document/Ars/Lictor", "E:/Document/Ars/Lictor-wt", "E:/Document/Ars", "E:/Document/Ars/Other", "C:/repos/LP", "C:/repos/LP-x",
    "C:/repos/Ludus-1", "C:/repos/ludo-y", "D:/作業/日本語/中", "", "Concordia", "C:/repos/Old/", "C:/repos",
  ].map((input) => ({ input, output: repo.findByRepoPath(input)?.code ?? null })),
  by_repo_origin: [
    "ludiars/concordia", "git@github.com:LUDIARS/Concordia.git", "LUDIARS/not-registered", "LUDIARS/Lictor", "https://github.com/ludiars/lictor/",
    "", "  ", "a.b/c-d", "HTTPS://GITHUB.COM/a.b/c-d.GIT/", "o/r.git", "owner/.git", "https://github.com/LUDIARS/Old",
  ].map((input) => ({ input, output: repo.findByRepoOrigin(input)?.code ?? null })),
};

// 3. Discord の上限を超える登録簿 (切り詰め)
raw.exec("DELETE FROM project_codes; DELETE FROM project_code_renames;");
const bulk = [];
for (let i = 0; i < 150; i++) {
  const code = `P${String(i).padStart(3, "0")}`;
  bulk.push(base(code, `プロジェクト-${i}-${"x".repeat(i % 17)}`, `C:/bulk/${code}`, { domain_review: i % 3 === 0 ? 1 : 0 }));
}
insertRows(bulk);
await repo.refresh();
// 一覧の口の形は上で確かめたので、ここでは Discord の切り詰めだけ (期待値の大きさを抑える)
const bulkSnapshot = await snapshot(["/v1/project-codes/P149/origin"], false);

// 純関数
const resolverRows = [
  { code: "Cc", project: "Concordia", repo_path: "E:/Document/Ars/Concordia" },
  { code: "Li", project: "Lictor", repo_path: "E:/Document/Ars/Lictor" },
  { code: "Ar", project: "Ars", repo_path: "E:/Document/Ars" },
  { code: "Ab", project: "Ars-Base", repo_path: "E:/Document/Ars/Ars-Base" },
  { code: "LD", project: "Ludus", repo_path: "E:\\Ludus\\" },
];
const resolver = createProjectResolver(resolverRows.map((r) => ({ ...r, repo_origin: null, domain_review: 0, github_issue_workflow: 0, added_by: "t", created_at: 1, updated_at: 1 })));
const repoPaths = [
  "E:/Document/Ars/Concordia", "E:\\Document\\Ars\\Concordia\\", "e:/document/ars/concordia", "E:/Document/Ars/.wt-Concordia-inquiry",
  "E:/Document/Ars/WT-Lictor-x", "E:/Document/Ars/.worktree-ars-base-1", "E:/Document/Ars/Concordia-feature", "E:/x/ars", "E:/x/Ars-Base-2",
  "", "/", "C:/somewhere/Else/", "Plain", "E:/Ludus", "E:/x/ludus-",
];
const texts = [
  ["[Cc] fix", ""], ["Cc spawn fix", ""], ["cc spawn fix", ""], ["[cc] spawn fix", ""], ["fix in concordia", ""], ["xConcordia", ""],
  ["Concordia_x", ""], ["CONCORDIA!", ""], ["", "body mentions [Li]"], ["[[Cc]", ""], ["[] [ Li ]", ""], ["LDx", ""], ["ALD", ""],
  ["aLD", ""], ["ars-base work", ""], ["Ars work", ""], ["nothing here", ""], ["[Unknown] Lictor", ""], ["日本語Li日本語", ""],
];
const pure = {
  owner_repo_from_origin: [
    "https://github.com/LUDIARS/Concordia.git", "https://github.com/LUDIARS/Concordia", "http://github.com/a/b/", "git@github.com:a/b.git",
    "  https://github.com/a/b  ", "HTTPS://GITHUB.COM/A/B.GIT", "https://github.com/a/b.git/", "https://github.com/a/b//",
    "https://github.com/a/.git", "https://github.com/a/b.git.git", "https://github.com/a/b/c", "https://gitlab.com/a/b",
    "https://user:pw@github.com/a/b", "github.com/a/b", "a/b", "", "https://github.com/a", "https://github.com//b",
    "https://github.com/a b/c", "git@github.com:a/b", "https://github.com/a/b.GiT", "https://github.com/日本/b",
  ].map((input) => ({ input, output: ownerRepoFromOrigin(input) })),
  notification_preference: [
    null, "", "null", "broken", "[]", "{}",
    JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "selected", subsidiary_ids: [" a ", "a", "", "b"] }),
    JSON.stringify({ enabled: false, hq: false, subsidiary_scope: "operating", subsidiary_ids: ["a"] }),
    JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "selected", subsidiary_ids: "a" }),
    JSON.stringify({ enabled: true, hq: 1, subsidiary_scope: "all", subsidiary_ids: [] }),
    JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "none" }),
  ].map((input) => ({ input, output: toNotificationPreferenceView(input) })),
  clip: [
    ["short", 10], ["exactly-10", 10], ["0123456789abc", 10], ["x".repeat(30), 20], ["x".repeat(30), 5], ["x".repeat(30), 0],
    ["line one\nline two   \nline three", 22], ["日本語".repeat(20), 25], ["🎉".repeat(20), 18], ["🎉".repeat(20), 17],
    ["a\n" + "b".repeat(40), 25],
  ].map(([value, max]) => {
    // UTF-16 の途中で切ると片割れのサロゲートが残る。JSON に書けないので U+FFFD に置き換えて残し、印を付ける
    // (C++ 版は UTF-8 で持つので、同じところを U+FFFD にする)
    const output = clipProjectCodeList(value, max);
    const wellFormed = output.toWellFormed();
    return wellFormed === output ? { value, max, output } : { value, max, output: wellFormed, lone_surrogate_replaced: true };
  }),
  case_collision: [
    ["LD", ["LD", "Ld", "Lp"]], ["Cc", ["Cc", "Cr"]], ["ab", ["AB", "Ab", "aB", "ab", "x"]], ["Q", []],
  ].map(([code, registered]) => ({ code, registered, output: caseCollisionWarnings(code, registered) })),
  renamed_from: [
    { renames: [{ from_code: "A", to_code: "B", renamed_at: 1 }, { from_code: "B", to_code: "C", renamed_at: 2 }], registered: ["C"] },
    { renames: [{ from_code: "LwP", to_code: "LP", renamed_at: 1 }], registered: ["LP", "LwP"] },
    { renames: [{ from_code: "A", to_code: "B", renamed_at: 1 }, { from_code: "B", to_code: "A", renamed_at: 2 }], registered: ["A"] },
    { renames: [{ from_code: "X", to_code: "B", renamed_at: 3 }, { from_code: "Y", to_code: "B", renamed_at: 3 }, { from_code: "Z", to_code: "X", renamed_at: 1 }], registered: ["B", "Y"] },
  ].map((c) => ({ ...c, output: Object.fromEntries(renamedFromByCode(c.renames, new Set(c.registered))) })),
  resolver: {
    rows: resolverRows,
    code_for_repo: repoPaths.map((input) => ({ input, output: resolver.codeForRepo(input) })),
    codes_for_repos: [
      ["E:/Document/Ars", "E:/Document/Ars/Concordia", "E:/Document/Ars/Lictor"], ["E:/Document/Ars"],
      ["E:/Document/Ars/Lictor", "E:/Document/Ars/Concordia", "E:/Document/Ars/.wt-Lictor-fix"], ["nowhere"], [],
      ["E:/Document/Ars", "E:/x/ars"],
    ].map((input) => ({ input, output: resolver.codesForRepos(input) })),
    target_from_text: texts.map(([title, body]) => ({ title, body, output: resolver.targetFromText(title, body) })),
  },
  resolve_service_port: [
    { code: "a", port: 4240, catalog_snapshot: { port: 9999 } }, { code: "a", port: null, catalog_snapshot: { port: 4240 } },
    { code: "a", catalog_snapshot: { port: 4240 } }, { code: "a", port: 0, catalog_snapshot: { port: 70000 } },
    { code: "a", port: 1.5, catalog_snapshot: null }, { code: "a" }, { code: "a", port: 65535 }, { code: "a", port: "80", catalog_snapshot: { port: 81 } },
    { code: "a", port: 4240.0 }, { code: "a", port: -1, catalog_snapshot: { port: 1 } },
  ].map((service) => ({ service, output: resolveServicePort(service) })),
  fallback_candidates: [
    { remembered: { port: 5001, at: 0 }, declared: 4240, now: 10 }, { remembered: { port: 4240, at: 0 }, declared: 4240, now: 10 },
    { remembered: { port: 5001, at: 0 }, declared: 4240, now: 30 * 60_000 + 1 }, { remembered: { port: 5001, at: 0 }, declared: 4240, now: 30 * 60_000 },
    { remembered: { port: 0, at: 0 }, declared: 70000, now: 1 }, { remembered: null, declared: null, now: 1 },
    { remembered: { port: 5001, at: 100 }, declared: null, now: 50 }, { remembered: { port: 5001, at: 0 }, declared: 4240, now: 10, ttlMs: 5 },
  ].map((input) => ({ input, output: revisorFallbackCandidates(input) })),
};

const fixture = {
  note: "TS 版 (src/) で書き出した P7a の期待値。native/parity/tools/project_codes.mjs で作り直す",
  schema: {
    project_codes: { sql: createSql("project_codes"), columns: tableInfo("project_codes") },
    project_code_renames: { sql: createSql("project_code_renames"), columns: tableInfo("project_code_renames") },
  },
  columns: COLUMNS,
  scenarios: [
    { name: "empty", rows: [], renames: [], ...empty },
    { name: "populated", rows, renames, ...populated, lookups },
    { name: "bulk", rows: bulk, renames: [], ...bulkSnapshot },
  ],
  pure,
};
process.stdout.write(`${JSON.stringify(fixture, null, 1)}\n`);
