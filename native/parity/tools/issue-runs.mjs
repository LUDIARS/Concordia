// P9-16、GitHub の Issue から作業を始める流れの期待値を TS 版で書き出す。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/issue-runs.mjs > native/parity/fixtures/issue-runs.json
// 動かすのは TS 版そのもの: src/github/*.ts・src/db/github-{issue-runs,actors}-repo.ts・src/api/github.ts。
// gh と委託 (delegation) だけは差し替える。GitHub には繋がない。TS 版の委託は、C++ 版では連合のタスク台帳へ積む 1 件にあたる。
// 本文のファイルの道と run の ID は、実行ごとに変わらないよう <body>・<run 番号> に置き換える。
import crypto from "node:crypto";
import { mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { register, syncBuiltinESMExports } from "node:module";
import { tmpdir } from "node:os";
import { join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
let sequence = 0;
crypto.randomUUID = () => `${String(++sequence).padStart(8, "0")}-0000-4000-8000-${String(sequence).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { classifyIssueEvent, issueBranchName } = await load("github/issue-event.ts");
const { authorizeIssueTrigger } = await load("github/authorization.ts");
const { issueBodySha256 } = await load("github/dispatch-state.ts");
const { githubSignature } = await load("github/signature.ts");
const { decideRunTransition, advanceIssueRuns } = await load("github/tracker.ts");
const text = await load("github/text.ts");
const { createGithubGateway } = await load("github/gh-cli.ts");
const { createGithubWorkflowConfig } = await load("github/config.ts");
const { dispatchReadyIssueRuns, hasVerifiedStoredBody } = await load("github/dispatch.ts");
const { pollLabeledIssues } = await load("github/worker.ts");
const { makeGithubIssueRunsRepo, makeGithubDeliveryLog } = await load("db/github-issue-runs-repo.ts");
const { GithubActorsRepo } = await load("db/github-actors-repo.ts");
const { githubRouter } = await load("api/github.ts");

//---- 判断

const base = { action: "labeled", label: { name: "Cc" }, repository: { full_name: "acme/widget" }, sender: { login: "alice" },
  issue: { number: 7, title: "ボタンを直す", body: "本文", html_url: "https://github.com/acme/widget/issues/7", user: { login: "bob" }, labels: [{ name: "bug" }, { name: "cc" }] } };
const withIssue = (over) => ({ ...base, issue: { ...base.issue, ...over } });
const classify = [
  ["issues", base], ["issues", { ...base, label: { name: " cC " } }], ["issues", { ...base, label: { name: "bug" } }], ["issues", { ...base, label: null }], ["issues", { ...base, label: undefined }],
  ["issues", { ...base, action: "opened" }], ["issues", { ...base, action: "reopened", label: undefined }], ["issues", { ...withIssue({ labels: ["Cc"] }), action: "opened" }],
  ["issues", { ...withIssue({ labels: [null, 3, {}] }), action: "opened" }], ["issues", { ...withIssue({ labels: "Cc" }), action: "opened" }], ["issues", { ...base, action: "closed" }], ["issues", { ...base, action: 3 }],
  ["issues", withIssue({ pull_request: {} })], ["issues", withIssue({ pull_request: null })], ["issues", withIssue({ pull_request: "" })], ["issues", withIssue({ number: "7" })], ["issues", withIssue({ number: 7.5 })],
  ["issues", withIssue({ title: null, body: null, html_url: 3, user: null })], ["issues", { ...base, sender: null }], ["issues", { ...base, sender: { login: "" } }], ["issues", { ...base, repository: null }],
  ["issues", { ...base, repository: { full_name: "" } }], ["issues", { ...base, issue: null }], ["issues", null], ["issues", "x"], ["pull_request", base], ["", base],
].map(([event, payload]) => ({ event, payload: payload ?? null, result: classifyIssueEvent({ event, payload, label: "Cc" }) }));

const branches = ["Fix the Button!", "ボタンを直す", "", "---", "Add  API v2 / 認証 (OAuth)", "a".repeat(60), `${"ab-".repeat(20)}`, "x".repeat(39) + "-yz", "🎉 Party", "UPPER_case.Name"].map((title) => ({ title, branch: issueBranchName(12, title) }));
const hashes = ["", "本文", "本文\n\n", "  本文 \u3000\n", "\r\n"].map((body) => ({ body, sha256: issueBodySha256(body) }));
const signatures = [["secret", "{}"], ["鍵", "本文"]].map(([secret, body]) => ({ secret, body, header: githubSignature(secret, body) }));

const row = (code, repo_origin, on) => ({ code, project: `${code} project`, repo_path: `/w/${code}`, repo_origin, github_issue_workflow: on });
const registry = [row("Wd", "https://github.com/Acme/Widget.git", 1), row("Of", "acme/off", 0), row("No", null, 1), row("Gd", "git@github.com:acme/gadget.git", 1), row("Bd", "not a repo", 1)];
const authorize = [["acme/widget", "alice", "bob", ["alice"]], ["ACME/widget", "carol", "Alice", [" ALICE "]], ["acme/widget", "carol", "bob", ["alice"]], ["acme/widget", "", "", [""]], ["acme/widget", "alice", "bob", []],
  ["acme/off", "alice", "alice", ["alice"]], ["acme/none", "alice", "alice", ["alice"]], ["", "alice", "alice", ["alice"]], ["https://github.com/acme/gadget", "x", "alice", ["alice"]]]
  .map(([repo, actor, author, trusted]) => {
    const result = authorizeIssueTrigger({ projects: registry, repoOrigin: repo, actor, issueAuthor: author, trustedActors: trusted });
    return { repo, actor, author, trusted, result: { ...result, project: result.project?.code ?? null } };
  });

const runRow = (over = {}) => ({ id: "run-1", repo_origin: "acme/widget", issue_number: 7, issue_title: "ボタンを直す", issue_url: "https://github.com/acme/widget/issues/7", label: "Cc", actor: "alice", issue_author: "bob",
  issue_body_sha256: "h", project_code: "Wd", repo_path: "/w/Wd", branch: "cc-issue-7", status: "running", delegation_run_id: null, local_pr_id: null, github_pr_url: null, detail: null, created_at: now, updated_at: now, ...over });
const localPr = (over = {}) => ({ id: "pr-1", repository: "acme/widget", headRef: "cc-issue-7", status: "open", checkStatus: "pending", ...over });
const transitions = [];
for (const status of ["queued", "dispatching", "dispatch_unknown", "awaiting_approval", "ready", "running", "pr_submitted", "review_passed", "published", "failed"]) {
  for (const issue_body_sha256 of ["h", null]) for (const age of [0, 299_999, 300_000]) for (const storedBodyVerified of [false, true]) {
    if (status !== "queued" && (storedBodyVerified || issue_body_sha256 === null)) continue;
    for (const [delegationStatus, delegationError] of [[null, null], ["running", null], ["completed", null], ["failed", "落ちました"]]) {
      for (const pr of [null, localPr(), localPr({ checkStatus: "test_ok" }), localPr({ checkStatus: "failed" }), localPr({ checkStatus: "action_required" }), localPr({ status: "merged", checkStatus: "test_ok" }), localPr({ status: "closed" })]) {
        if (!["running", "pr_submitted", "review_passed"].includes(status) && (pr || delegationStatus)) continue;
        if (age !== 0 && ["running", "pr_submitted", "review_passed"].includes(status)) continue;
        const run = runRow({ status, issue_body_sha256, updated_at: now - age });
        const result = decideRunTransition({ run, delegationStatus, delegationError, localPr: pr, storedBodyVerified, now });
        transitions.push({ run: { status, issue_body_sha256, age }, delegationStatus, delegationError, localPr: pr, storedBodyVerified, result });
      }
    }
  }
}

//---- 文

const publics = ["", "ふつうの文", "token ghp_abcdefghijklmnopqrstuvwxyz0123456789 と C:\\Users\\me\\x.txt", "http://localhost:17330/v1/x?y=1 と HTTPS://127.0.0.1、http://127.0.0.1234/a", "http://10.0.0.5:80/a http://192.168.1.2 http://172.16.0.1/ http://172.32.0.1/ http://172.9.0.1",
  "xhttp://localhost/ http://example.com/ http://100.1.1.1/ http://10.0.0/", "`/home/user/a` /tmp/x<b> /var/log/x、/etc/ /opt/x a/Users/b/c", "\\\\server\\share\\a と D:/data/x と https://example.com/c:/x と 12C:\\x", "`C:\\` と C:/>",
  "あ".repeat(4000), "あ".repeat(4001), `x${"😀".repeat(2000)}`, "http://localhost\u3000の後", "Authorization: Bearer abcdef0123456789abcdef"].map((value) => ({ value, result: text.sanitizeGithubPublicText(value) }));
const titled = ["ボタンを直す", "", "  前後の空白  ", "長".repeat(130), "x".repeat(120)].map((issue_title) => ({ issue_title, title: text.pullRequestTitle({ issue_number: 7, issue_title }) }));
const run = runRow();
const texts = {
  run, awaiting: text.awaitingApprovalComment(run), accepted: text.acceptedComment(run),
  rejected: ["理由です", "  ", "http://localhost/x が落ちる"].map((reason) => [reason, text.approvalRejectedComment(reason)]),
  skipped: ["", "変えません"].map((reason) => [reason, text.skippedComment(reason)]), failed: ["", "/home/me/x が無い"].map((reason) => [reason, text.failedComment(reason)]),
  published: ["", "直した\n- a"].map((summary) => [summary, text.publishedComment({ prUrl: "https://github.com/acme/widget/pull/9", summary })]),
  body: ["", "直した C:\\w\\x"].map((summary) => [summary, text.pullRequestBody({ run, summary, reviewNote: "- 審査を通過" })]),
};

//---- 一続きの手順

const { db, raw } = await openTsDb(load);
const bodyDir = mkdtempSync(join(tmpdir(), "cc-parity-issues-"));
const settings = new Map([["github.trusted_actors", '["alice"]']]);
const secrets = new Map([["webhook_secret_enc", "shared-secret"], ["webhook_secret_enc:acme/widget", "widget-secret"]]);
const config = createGithubWorkflowConfig({ store: { get: (key) => settings.get(key) ?? null }, env: {},
  config: { get: (key) => secrets.get(key) ?? null, compareAndSwap: async () => true }, secretBox: { encrypt: (value) => value, decrypt: (value) => value } });
const projects = { list: () => registry, listGithubIssueWorkflow: () => registry.filter((r) => r.github_issue_workflow === 1) };
const runs = makeGithubIssueRunsRepo(db);
const ids = new Map();
const masked = (value) => [...ids].reduce((all, [id, name]) => all.replaceAll(id, name), JSON.stringify(value));
const mask = (value) => JSON.parse(masked(value));

// 差し替えの gh。answers は次の呼び出しに返す物
const calls = [];
const world = { issues: {}, events: {}, prByHead: null, commentFails: false, createFails: false, submitFails: false, pushFails: false, enabled: true, delegations: new Map(), localPrs: [] };
const runner = { run: async (args) => {
  const list = [...args];
  const at = list.indexOf("--body-file");
  const body = at >= 0 ? readFileSync(list[at + 1], "utf8") : null;
  if (at >= 0) list[at + 1] = "<body>";
  calls.push(body === null ? { gh: list } : { gh: list, body });
  if (list[0] === "issue" && list[1] === "comment") { if (world.commentFails) throw new Error("gh failed"); return ""; }
  if (list[0] === "issue") { const found = world.issues[list[list.indexOf("--repo") + 1]]; if (!found) throw new Error("gh failed"); return JSON.stringify(found); }
  if (list[0] === "api") { const found = world.events[list[5]]; if (!found) throw new Error("gh failed"); return JSON.stringify(found); }
  if (list[1] === "list") return JSON.stringify(world.prByHead ? [{ url: world.prByHead }] : []);
  if (world.createFails) return "warning: no url\n";
  return "Creating pull request\nhttps://github.com/acme/widget/pull/9\n";
} };
const github = createGithubGateway(runner);
let tasks = 0;
const dispatch = { runs, projects, config, github, actors: new GithubActorsRepo(db), issueBodyDir: bodyDir,
  invoke: async (input) => {
    if (world.submitFails) return { ok: false, error: "台帳がありません" };
    const id = `task-${++tasks}`;
    calls.push({ submit: { id, repo: input.args.repo, issue: input.args.issue_number, branch: input.args.branch } });
    world.delegations.set(id, { id, status: "running", error: null });
    return { ok: true, run: { id } };
  } };
const tracker = { runs, github, dispatch, projects, config, baseBranch: () => config.baseBranch(),
  pusher: { push: async (input) => { calls.push({ push: input }); if (world.pushFails) throw new Error("revisor push failed (exit 1)"); } },
  findDelegationRun: async (id) => world.delegations.get(id) ?? null, findDelegationRunByTriggeredBy: async () => null, listLocalPrs: async () => world.localPrs,
  hasVerifiedStoredBody: (r) => hasVerifiedStoredBody(dispatch, r) };
const deliveries = makeGithubDeliveryLog(db);
const app = githubRouter({ runs, config, dispatch, markDelivery: (id, event) => deliveries.markProcessed(id, event), pollOnce: () => pollLabeledIssues(tracker), isEnabled: () => world.enabled });

const steps = [];
const refresh = () => { for (const r of raw.prepare("SELECT id, issue_number FROM github_issue_runs").all()) ids.set(r.id, `<run ${r.issue_number}>`); };
const finish = (step) => {
  refresh();
  const rows = raw.prepare("SELECT * FROM github_issue_runs ORDER BY issue_number, repo_origin").all().map((r) => ({ ...r }));
  steps.push(JSON.parse(masked({ at: now, ...step, calls: calls.splice(0), rows })));
};
const set = (over) => { Object.assign(world, over); steps.push({ at: now, set: structuredClone({ ...over }) }); };
const byNumber = (target) => target.replace(/<run (\d+)>/, (_, n) => raw.prepare("SELECT id FROM github_issue_runs WHERE issue_number = ?").get(Number(n))?.id ?? "none");
const http = async (method, target, body, headers = {}) => {
  now += 1000;
  const result = await callRoute(app, method, byNumber(target), body, { headers });
  finish({ http: { method, target, body: body ?? null, headers }, status: result.status, response: JSON.parse(result.body) });
};
let delivery = 0;
const hook = async (payload, { event = "issues", secret = "widget-secret", id = `d-${++delivery}`, signature } = {}) => {
  const body = typeof payload === "string" ? payload : JSON.stringify(payload);
  const headers = { "x-github-event": event, "x-hub-signature-256": signature ?? githubSignature(secret, body) };
  if (id) headers["x-github-delivery"] = id;
  await http("POST", "/webhook", body, headers);
};
const track = async () => { await dispatchReadyIssueRuns(dispatch); await advanceIssueRuns(tracker); finish({ track: true }); };
const poll = async () => finish({ poll: await pollLabeledIssues(tracker) });
const task = (id, status, error = null) => { Object.assign(world.delegations.get(id), { status, error }); steps.push({ at: now, task: { id, status } }); };
const issue = (number, over = {}, more = {}) => ({ ...base, ...more, issue: { ...base.issue, number, title: `Fix ${number}`, body: `本文 ${number}\n---\n\n続き\n`, html_url: `https://github.com/acme/widget/issues/${number}`, ...over } });

//受け口の守り
await hook(base, { secret: "shared-secret" });
await hook(base, { signature: "" });
await hook("{", { secret: "shared-secret" });
await hook("{}", { event: "ping", secret: "shared-secret" });
await hook(base, { id: "" });
await hook(base, { event: "issue_comment" });
set({ enabled: false });
await hook(issue(1));
await http("POST", "/issue-runs/none/approve", {});
await http("POST", "/issue-runs/none/retry", {});
set({ enabled: true });
//信頼する人: 受けてから PR まで
await hook(issue(1), { id: "first" });
await hook(issue(1), { id: "first" });
await hook(issue(1));
now += 60_000;
await track();
set({ localPrs: [localPr({ id: "pr-other", repository: "acme/gadget", headRef: "cc-issue-1-fix-1" }), localPr({ headRef: "cc-issue-1-fix-1", body: "直した内容 /home/me/x" })] });
await track();
await track();
set({ localPrs: [localPr({ headRef: "cc-issue-1-fix-1", body: "直した内容 /home/me/x", checkStatus: "test_ok" })] });
now += 60_000;
await track();
await track();
//信頼しない人: 承認・却下・対象から外れた
await hook(issue(2, { user: { login: "mallory" } }, { sender: { login: "Eve" } }));
await track();
await http("POST", "/issue-runs/<run 2>/retry", {});
await http("POST", "/issue-runs/<run 2>/approve", {});
await http("POST", "/issue-runs/<run 2>/approve", {});
await http("POST", "/issue-runs/<run 2>/reject", { reason: "x" });
await hook(issue(3, { user: null }, { sender: { login: "eve" } }));
await http("POST", "/issue-runs/<run 3>/reject", {});
await http("POST", "/issue-runs/<run 3>/reject", { reason: " ", extra: 1 });
await http("POST", "/issue-runs/<run 3>/reject", { reason: " 対象外です http://10.0.0.1/x " });
await hook(issue(4, { user: { login: "eve" } }, { sender: { login: "eve" } }));
registry[0].github_issue_workflow = 0;
steps.push({ at: now, workflow: { code: "Wd", on: false } });
await http("POST", "/issue-runs/<run 4>/approve", {});
await hook(issue(5));
registry[0].github_issue_workflow = 1;
steps.push({ at: now, workflow: { code: "Wd", on: true } });
await hook({ ...issue(5), repository: { full_name: "acme/unknown" } }, { secret: "shared-secret" });
//積めない・本文が変わった・コメントが出せない
set({ submitFails: true });
await hook(issue(6));
set({ submitFails: false, commentFails: true });
await hook(issue(7));
set({ commentFails: false });
await hook(issue(8));
await hook(issue(9, { user: { login: "eve" } }, { sender: { login: "eve" } }));
writeFileSync(join(bodyDir, "acme__widget-9.md"), "書き換えた");
steps.push({ at: now, write: { name: "acme__widget-9.md", content: "書き換えた" } });
await http("POST", "/issue-runs/<run 9>/approve", {});
//委託の終わり方。run 2 は完了、run 7 は失敗、run 8 は審査で止まる
task("task-2", "completed");
task("task-3", "failed", "作業を引き受けたランナーが失敗を返しました");
set({ localPrs: [localPr({ id: "pr-8", headRef: "cc-issue-8-fix-8" })] });
await track();
set({ localPrs: [localPr({ id: "pr-8", headRef: "cc-issue-8-fix-8", checkStatus: "action_required" })] });
await track();
//拾い直しとやり直し。ラベルを付けた人が分からない物は始めない
const listed = (number, over = {}) => ({ number, title: `Fix ${number}`, body: `本文 ${number}`, url: `https://github.com/acme/widget/issues/${number}`, labels: [{ name: "Cc" }], author: { login: "bob" }, ...over });
const labeled = (login, over = {}) => ({ event: "labeled", label: { name: "Cc" }, actor: { login }, ...over });
set({ issues: { "Acme/Widget": [listed(7), listed(10), listed(11), listed(12), listed(13, { labels: [{ name: "Cc2" }] }), listed(14, { author: null }), { number: "x" }], "acme/gadget": [listed(10)] },
  events: { "repos/Acme/Widget/issues/7/events": [[labeled("alice")]], "repos/Acme/Widget/issues/10/events": [[labeled("eve")], [labeled("alice", { label: { name: "cC" } }), { event: "closed" }]], "repos/Acme/Widget/issues/11/events": [[{ event: "labeled", label: { name: "bug" }, actor: { login: "alice" } }]],
    "repos/Acme/Widget/issues/14/events": [[labeled("alice"), labeled("eve")]] } });
await poll();
await poll();
await http("POST", "/issue-runs/<run 6>/retry", {});
await http("POST", "/issue-runs/<run 7>/retry", {});
await http("POST", "/issue-runs/<run 10>/retry", {});
await http("POST", "/issue-runs/none/retry", {});
await http("POST", "/issue-runs/none/reject", { reason: "x" });
await http("GET", "/issue-runs?limit=2");
await http("GET", "/issue-runs?status=skipped,%20failed,");
for (const query of ["status=nope", "limit=0", "limit=501", "limit=1.5", "limit=x", "limit=", "status=%20"]) await http("GET", `/issue-runs?${query}`);
//公開の失敗と、もうある PR
await hook(issue(20));
await hook(issue(21));
await hook(issue(22));
const three = (over) => [20, 21, 22].map((n) => localPr({ id: `pr-${n}`, headRef: `cc-issue-${n}-fix-${n}`, checkStatus: "test_ok", ...over }));
set({ localPrs: three({}).slice(0, 1), pushFails: true });
await track();
await track();
set({ localPrs: three({}).slice(1, 2), pushFails: false, createFails: true });
await track();
await track();
set({ localPrs: three({}).slice(2), createFails: false, prByHead: "https://github.com/acme/widget/pull/5" });
await track();
await track();
//途中で止まった行の続き (落ちて残った queued・ready)
const leftover = (number, status, over = {}) => {
  const body = `残り ${number}`;
  now += 1000;
  const values = { ...runRow(), id: `left-${number}`, issue_number: number, issue_url: `https://github.com/acme/widget/issues/${number}`, issue_title: `Left ${number}`, branch: `cc-issue-${number}-left`, status, issue_body_sha256: issueBodySha256(body), created_at: now, updated_at: now, ...over };
  const columns = Object.keys(values);
  raw.prepare(`INSERT INTO github_issue_runs (${columns.join(",")}) VALUES (${columns.map(() => "?").join(",")})`).run(...Object.values(values));
  steps.push({ at: now, insert: values });
};
const place = (number) => {
  const content = ["<!--", "-->", "# x", "", "---", "", `残り ${number}`, ""].join("\n");
  writeFileSync(join(bodyDir, `acme__widget-${number}.md`), content);
  steps.push({ at: now, write: { name: `acme__widget-${number}.md`, content } });
};
set({ localPrs: [] });
leftover(30, "queued"); place(30);
leftover(31, "queued", { actor: "eve", issue_author: "eve" }); place(31);
leftover(32, "queued");
leftover(33, "ready"); place(33);
leftover(34, "ready", { project_code: "Of" }); place(34);
leftover(35, "queued", { issue_body_sha256: null, updated_at: now - 400_000 });
leftover(36, "queued", { updated_at: now - 400_000 });
leftover(37, "dispatch_unknown", { updated_at: now - 400_000 });
await track();
await hook({ ...issue(32), issue: { ...issue(32).issue, title: "Left 32", body: "残り 32\n" } });

const actors = raw.prepare("SELECT * FROM github_actors ORDER BY login").all().map((r) => ({ ...r }));
const received = raw.prepare("SELECT * FROM github_event_deliveries ORDER BY delivery_id").all().map((r) => ({ ...r }));
const files = Object.fromEntries(readdirSync(bodyDir).sort().map((name) => [name, readFileSync(join(bodyDir, name), "utf8")]));
rmSync(bodyDir, { recursive: true });
const tables = Object.fromEntries(["github_issue_runs", "github_event_deliveries", "github_actors"].map((name) => [name, tableColumns(raw, name)]));

process.stdout.write(`${JSON.stringify({ classify, branches, hashes, signatures, authorize, projects: registry, transitions, publics, titled, texts, steps, actors, received, files, tables })}\n`);
