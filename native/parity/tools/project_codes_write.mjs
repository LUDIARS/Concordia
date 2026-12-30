// P8 の登録簿の書き込みと登録テストの期待値を TS 版で書き出す (計画の決定 54)。
//   ZOD_DIR=<zod 3 の node_modules/zod> node --experimental-transform-types --no-warnings native/parity/tools/project_codes_write.mjs
//     > native/parity/fixtures/project_codes_write.json
// 動かすのは TS 版そのもの: projectCodesRouter・ProjectCodesRepo・seedDomainReview (DB は node:sqlite に TS 版の移行を当てた物)。
// git の検査だけは決まった答えの代わりにし、Revisor は登録を覚えるだけの偽物にする。時計は 1 手ごとに 1 進む。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";
import { callRoute } from "./hono-call.mjs";

if (!process.env.ZOD_DIR) throw new Error("ZOD_DIR is required");
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });
const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const schema = await load("db/schema.ts");
const { ProjectCodesRepo } = await load("db/project-codes-repo.ts");
const { seedDomainReview } = await load("db/domain-review-seed.ts");
const { projectCodesRouter } = await load("api/project-codes.ts");

let clock = 1000;
Date.now = () => clock;

const raw = new DatabaseSync(":memory:");
const wrap = (fn) => (...args) => {
  raw.exec("BEGIN IMMEDIATE");
  try { const r = fn(...args); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
};
schema.applyMigrations({
  prepare: (sql) => { const s = raw.prepare(sql); return { all: (...p) => s.all(...p), get: (...p) => s.get(...p), run: (...p) => s.run(...p) }; },
  exec: (sql) => raw.exec(sql),
  pragma: (text) => raw.exec(`PRAGMA ${text}`),
  transaction: (fn) => Object.assign(wrap(fn), { immediate: wrap(fn), deferred: wrap(fn), exclusive: wrap(fn) }),
});
const port = {
  kind: "sqlite",
  query: async (sql, params = []) => raw.prepare(sql).all(...params),
  exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
  transaction: async (fn) => {
    raw.exec("BEGIN IMMEDIATE");
    try { const r = await fn(port); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
  },
};
const repo = new ProjectCodesRepo(port);
await repo.ready;

// 作業の根 /w の中の偽のリポジトリ。[渡した道, git の top, origin]
const repos = {
  "/w/Concordia": ["/w/Concordia", "https://github.com/LUDIARS/Concordia.git"],
  "/w/Concordia/src": ["/w/Concordia", "https://github.com/LUDIARS/Concordia.git"],
  "/w/Lictor": ["/w/Lictor", null],
  "/w/Ars": ["/w/Ars", "git@github.com:LUDIARS/Ars.git"],
  "/w/Other": ["/w/Other", "https://github.com/someone/Other"],
  "/w/linked": ["/outside/linked", null],
  "/w/plain": null,
};
const inside = (path) => (path.startsWith("/w/") && path in repos);
const repoContext = {
  isWithinWorkspace: async (path) => inside(path),
  inspectImplementationRepo: async (path) => {
    if (!repos[path]) throw new Error("not a repo");
    return { repoPath: repos[path][0], repoOrigin: repos[path][1], branch: "main" };
  },
};
const testCase = (name, extra = {}) => ({ name, command: "npm", args: ["test"], cwd: ".", timeoutMs: 600000, kinds: null, runtime: false, always: false, ...extra });
const initialRecords = [
  { repository: "ludiars/concordia", rootPath: "E:\\elsewhere", baseRef: "main", testCases: [testCase("unit", { kinds: ["code"], always: true }), testCase("lint", { timeoutMs: 1500.5 })] },
  { repository: "x/y", rootPath: "/W/Lictor/", baseRef: "dev", workflow: "github", testCases: [testCase("only")] },
];
let records = structuredClone(initialRecords);
let fail = null; // "list" か "save"
const revisor = {
  listRepositories: async () => { if (fail === "list") throw new Error("down"); return structuredClone(records); },
  setRepositoryWorkflow: async (record, workflow) => { if (fail === "save") throw new Error("no"); records.find((r) => r.repository === record.repository).workflow = workflow; },
  setRepositoryTestCases: async (record, testCases) => { if (fail === "save") throw new Error("no"); records.find((r) => r.repository === record.repository).testCases = testCases; },
};
const notices = [];
const router = projectCodesRouter({ repo, resolveWorkspaceRoots: () => ["/w"], revisor, repoContext, armProjectNotice: async (event) => void notices.push(event) });

const long = (n) => "x".repeat(n);
const policy = (extra = {}) => ({ enabled: true, hq: false, subsidiary_scope: "operating", ...extra });
const steps = [
  // 登録
  ["POST", "", undefined], ["POST", "", {}], ["POST", "", { code: "1a", repo_path: " ", extra: 1, project: "-x", repo_origin: "https://u:p@github.com/a/b", added_by: " " }],
  ["POST", "", { code: "Cc", repo_path: "/elsewhere/x" }], ["POST", "", { code: "Cc", repo_path: "/w/plain" }], ["POST", "", { code: "Cc", repo_path: "/w/linked" }],
  ["POST", "", { code: " Cc ", repo_path: "/w/Concordia/src" }], ["POST", "", { code: "Cc", repo_path: "/w/Concordia", added_by: "other" }],
  ["POST", "", { code: "Cc", repo_path: "/w/Lictor" }], ["POST", "", { code: "CC", repo_path: "/w/Concordia" }],
  ["POST", "", { code: "CC", repo_path: "/w/Lictor", project: "concordia" }],
  ["POST", "", { code: "CC", repo_path: "/w/Lictor", repo_origin: "HTTPS://github.com/ludiars/concordia.git" }],
  ["POST", "", { code: "cc", repo_path: "/w/Lictor", added_by: "discord:5" }], ["POST", "", { code: "Ar", repo_path: "/w/Ars" }], ["POST", "", { code: "Ot", repo_path: "/w/Other" }],
  // 更新
  ["PATCH", "/Zz", { domain_review: true }], ["PATCH", "/Cc", undefined], ["PATCH", "/Cc", { domain_review: 1, deploy_notify: [{ kind: "mail", target: 1 }], nope: 1 }],
  ["PATCH", "/Cc", {}], ["PATCH", "/Cc", { domain_review: false, ddd_enabled: true, contract_enabled: true, tests_required: true, ontime_tests_required: true, conflux_flow: true }],
  ["PATCH", "/Cc", { deploy_notify: [{ target: " 12 ", kind: "discord" }, { kind: "slack", target: "" }], tests_required: false }],
  ["PATCH", "/Cc", { deploy_notification: policy(), release_notification: policy({ subsidiary_scope: "all", subsidiary_ids: ["a"] }) }],
  ["PATCH", "/Cc", { deploy_notification: policy({ subsidiary_scope: "selected", subsidiary_ids: [" s1 "] }) }],
  ["PATCH", "/Cc", { deploy_notification: policy({ subsidiary_scope: "selected" }) }], ["PATCH", "/Cc", { release_notification: { enabled: true, x: 1 } }],
  ["PATCH", "/Cc", { code: "cc" }], ["PATCH", "/Cc", { code: "Cx", repo_origin: null }], ["PATCH", "/Cx", { code: "Cc" }], ["PATCH", "/Cc", { project: "OTHER" }],
  ["PATCH", "/Cc", { repo_path: "/w/Lictor" }], ["PATCH", "/Cc", { repo_path: "/w/plain" }], ["PATCH", "/Cc", { repo_path: "/w/Concordia", project: "Renamed" }],
  ["PATCH", "/Cc", { repo_origin: "https://github.com/someone/Other" }], ["PATCH", "/cc", { repo_origin: "git@github.com:LUDIARS/Lictor.git", project: "日本語" }],
  // 一つずつの切り替え
  ["PUT", "/Cc/github-issue-workflow", {}], ["PUT", "/Zz/github-issue-workflow", { enabled: true }], ["PUT", "/cc/github-issue-workflow", { enabled: true }],
  ["PUT", "/Cc/github-issue-workflow", { enabled: true }], ["PUT", "/Cc/github-issue-workflow", { enabled: false }],
  ["PUT", "/Cc/public-issues", { enabled: "1" }], ["PUT", "/Zz/public-issues", { enabled: true }], ["PUT", "/Cc/public-issues", { enabled: true }],
  ["PUT", "/Cc/team", { team_ids: [] }], ["PUT", "/Cc/subsidiary", { subsidiary_ids: [] }],
  // Revisor の workflow
  ["PUT", "/Cc/revisor-workflow", { workflow: "x" }], ["PUT", "/Zz/revisor-workflow", { workflow: "github" }], ["PUT", "/Ot/revisor-workflow", { workflow: "github" }],
  ["PUT", "/Cc/revisor-workflow", { workflow: "github" }], ["PUT", "/cc/revisor-workflow", { workflow: "revisor" }], "fail:list",
  ["PUT", "/Cc/revisor-workflow", { workflow: "revisor" }], ["GET", "/Cc/revisor-tests"], "fail:save", ["PUT", "/Cc/revisor-workflow", { workflow: "revisor" }],
  ["POST", "/Cc/revisor-tests", { name: "e2e", command: "npm" }], ["DELETE", "/Cc/revisor-tests/lint"], "fail:",
  // 登録テスト
  ["GET", "/Cc/revisor-tests"], ["GET", "/cc/revisor-tests"], ["GET", "/Ot/revisor-tests"], ["GET", "/Zz/revisor-tests"],
  ["POST", "/Cc/revisor-tests", undefined], ["POST", "/Cc/revisor-tests", { name: "", command: "a;b&c", args: ["ok", "%x%", 1], cwd: "../up", timeout_ms: 5, kinds: [], runtime: "no", z: 1 }],
  ["POST", "/Cc/revisor-tests", { name: "a", command: " ", cwd: "C:x", timeout_ms: 1.5, kinds: ["code", "zzz"] }], ["POST", "/Cc/revisor-tests", { name: "a", command: long(261), cwd: "/abs" }],
  ["POST", "/Cc/revisor-tests", { name: " e2e ", command: " npx ", args: ["playwright", ""] }],
  ["POST", "/Cc/revisor-tests", { name: "e2e", command: "npx" }],
  ["POST", "/Cc/revisor-tests", { name: "全部", command: "make", cwd: "a/..b\\c", timeout_ms: 1000, kinds: ["docs", "code"], runtime: true, always: true }],
  ["DELETE", "/Cc/revisor-tests/nope"], ["DELETE", "/Cc/revisor-tests/%E5%85%A8%E9%83%A8"], ["DELETE", "/cc/revisor-tests/only"],
  // 削除
  ["DELETE", "/Zz"], ["DELETE", "/Cc"], ["DELETE", "/Cc"],
];
const dump = () => ({
  project_codes: raw.prepare("SELECT * FROM project_codes ORDER BY code").all().map((r) => ({ ...r })),
  renames: raw.prepare("SELECT from_code, to_code, renamed_at FROM project_code_renames ORDER BY id").all().map((r) => ({ ...r })),
});
const out = { repos, records: initialRecords, steps: [] };
// 表と登録は変わった手だけに書く (無ければ前の手と同じ)
let before = {};
const changed = (now) => {
  const diff = Object.fromEntries(Object.entries(now).filter(([key, value]) => JSON.stringify(before[key]) !== JSON.stringify(value)));
  before = structuredClone(now);
  return diff;
};
for (const step of steps) {
  if (typeof step === "string") {
    fail = step.slice("fail:".length) || null;
    out.steps.push({ fail });
    continue;
  }
  const [method, path, body] = step;
  clock += 1;
  const response = await callRoute(router, method, path, body);
  out.steps.push({ method, path, ...(body === undefined ? {} : { body }), status: response.status, response: JSON.parse(response.body), ...changed({ db: dump(), records: structuredClone(records) }) });
}
out.notices = notices;
out.seed = [["Concordia", "https://github.com/LUDIARS/Concordia"], [" Ars ", "ludiars/ars"], ["x", "git@github.com:Melpot/x.git"], ["x", "melpot/x/"], ["x", "other/x"], ["x", null],
  ["x", " "], ["x", "https://gitlab.com/ludiars/x"], ["all-in-oneTest", "LUDIARS/a"], ["x", "ludiars"], ["x", "ludiars/a/b"]]
  .map(([project, repoOrigin]) => ({ project, repo_origin: repoOrigin, seed: seedDomainReview({ project, repoOrigin }) }));
process.stdout.write(`${JSON.stringify(out)}\n`);
