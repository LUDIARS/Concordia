// P7g の突き合わせの期待値を TS 版で書き出す (計画の決定 43)。
//   node --experimental-transform-types --no-warnings native/parity/tools/deploy_notices.mjs > native/parity/fixtures/deploy_notices.json
// パッケージは入れない。hono・zod などは ts-loader.mjs の代わりで通し、DB は node:sqlite に TS 版の移行を全部当てる。
// 動かすのは TS 版そのもの: 台帳の表の形・本文 (配備・リリース・新規プロジェクト)・メンションの崩し方・宛先の決め方
// (明示の設定・登録簿の引き当て)・Revisor の差分の引き方・3 つの口 (/v1/events/service-deployed・release-published・
// package-updates) を台本で・新規プロジェクトの控え・Cc 自身の配備・checkout 前進の deploy (claim → build → restart) と
// 知らせの重複の抑止。外への送信は globalThis.fetch を差し替えて記録する (Discord の REST は宛先と本文、webhook は URL と本文)。
// 子会社の候補は空 (P9) で、バウンティの節は無い。時刻は Date.now を差し替えて決める。作業ディレクトリの場所は <ROOT> と書く。
import { register } from "node:module";
import { DatabaseSync } from "node:sqlite";
import { mkdtempSync, mkdirSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zod: true } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);

let NOW_MS = Date.parse("2026-12-14T03:00:00.000Z");
Date.now = () => NOW_MS;

const schema = await load("db/schema.ts");
const { composeDeploymentNotice, handleServiceDeployment } = await load("deploy/service-deployed.ts");
const { SqliteDeploymentLedger, createDeploymentLookup, createDeploymentDelivery, sanitizeSlackMentions } = await load("deploy/service-deployed-runtime.ts");
const { composeReleaseNotice } = await load("deploy/release-published.ts");
const { SqliteReleaseNoticeLedger, createReleaseNoticeLookup } = await load("deploy/release-published-runtime.ts");
const { neutralizePackageUpdateText } = await load("deploy/package-updates.ts");
const { SqlitePackageUpdateLedger } = await load("deploy/package-updates-runtime.ts");
const { composeProjectCreatedNotice, handleProjectPushed } = await load("deploy/project-created.ts");
const { SqliteProjectNoticeLedger, createProjectNoticeDelivery } = await load("deploy/project-created-runtime.ts");
const { resolveDeploymentTargets } = await load("deploy/deployment-targets.ts");
const { parseNotificationPolicy } = await load("deploy/notification-target-policy.ts");
const { matchProjectRow } = await load("deploy/service-code-match.ts");
const { reportSelfDeployment } = await load("deploy/self-deployment.ts");
const { deployAfterCheckoutPublish, DEPLOY_CLAIM_SESSION_ID } = await load("deploy/deploy-service.ts");
const { describeDeployOutcome } = await load("deploy/outcome.ts");
const { startCheckoutPublishedDeployWatch } = await load("deploy/watch.ts");
const { TestingClaimsRepo } = await load("db/testing-claims-repo.ts");
const { serviceDeployedRouter } = await load("api/service-deployed.ts");
const { releasePublishedRouter } = await load("api/release-published.ts");
const { packageUpdatesRouter } = await load("api/package-updates.ts");
const { eventBus } = await load("events.ts");

const out = {};
const errorOf = (e) => (e instanceof Error ? e.message : String(e));
const plain = (v) => (v === undefined ? null : JSON.parse(JSON.stringify(v)));
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// ---- DB の口 (confirm_testing.mjs と同じ) ----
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
function dbPort(raw) {
  const queryable = (mode) => ({
    kind: "sqlite", mode,
    query: async (sql, params = []) => raw.prepare(sql).all(...params).map((row) => ({ ...row })),
    exec: async (sql, params = []) => ({ changes: Number(raw.prepare(sql).run(...params).changes) }),
  });
  return {
    ...queryable(undefined),
    closed: false,
    close: async () => undefined,
    transaction: async (run, options) => {
      raw.exec(options?.mode === "write" ? "BEGIN IMMEDIATE" : "BEGIN");
      try { const r = await run(queryable(options?.mode ?? "read")); raw.exec("COMMIT"); return r; } catch (e) { raw.exec("ROLLBACK"); throw e; }
    },
  };
}
function freshDb() {
  const raw = new DatabaseSync(":memory:");
  schema.applyMigrations(betterSqlite(raw));
  return raw;
}

// ---- 表の形 ----
{
  const db = freshDb();
  const table = (name) => ({
    sql: db.prepare("SELECT sql FROM sqlite_master WHERE type = 'table' AND name = ?").get(name).sql,
    columns: db.prepare(`PRAGMA table_info(${name})`).all().map((c) => ({ ...c })),
    indexes: db.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = ? AND sql IS NOT NULL ORDER BY name").all(name).map((r) => ({ ...r })),
  });
  out.schema = {};
  for (const name of ["service_deployment_ledger", "release_notice_ledger", "project_notice_ledger", "package_update_ledger"]) out.schema[name] = table(name);
}

// ---- 本文 ----
const deployEvent = (over = {}) => ({
  code: "revisor", previousHash: "0123456789abcdef", currentHash: "fedcba9876543210", version: "1.4.2",
  startedAt: "2026-12-14T03:00:00.000Z", restartCount: 0, ...over,
});
const changesOf = (prs, notice) => ({ from: "a", to: "b", commits: [], pullRequests: Array.from({ length: prs }, (_, i) => ({ number: i + 1, title: "t", author: "a", mergedAt: null })), markdown: "", notice });
out.compose_deployment = [];
for (const [event, changes] of [
  [deployEvent(), null],
  [deployEvent({ code: "memoria-server", version: "dev" }), changesOf(0, "")],
  [deployEvent(), changesOf(3, "  修正: ログの出力\n追加: 新しい口\r\n  ")],
  [deployEvent({ previousHash: "abc1234", currentHash: "def56789" }), changesOf(12, Array.from({ length: 14 }, (_, i) => `行 ${i + 1} <@123> @everyone`).join("\n"))],
  [deployEvent(), changesOf(1, "\n\n先頭が空行\n")],
]) {
  out.compose_deployment.push({ event, changes: changes ? { pullRequests: changes.pullRequests.length, notice: changes.notice } : null, text: composeDeploymentNotice(event, changes) });
}
const releaseEvent = (over = {}) => ({
  repository: "LUDIARS/Revisor", kind: "minor", tag: "v1.5.0", previousTag: "v1.4.0", version: "1.5.0", title: "  審査の高速化  ",
  notice: "- 速くなった\n- 直った", releaseUrl: "https://github.com/LUDIARS/Revisor/releases/tag/v1.5.0", publishedAt: "2026-12-14T03:00:00Z", ...over,
});
out.compose_release = [releaseEvent(), releaseEvent({ notice: "   ", previousTag: null, kind: "major" }), releaseEvent({ notice: "\n本文\n\n", releaseUrl: "  https://example.com/r  " })]
  .map((event) => ({ event, text: composeReleaseNotice(event) }));
out.compose_project_created = [
  { repository: "LUDIARS/Nova", code: "Nv", project: "Nova", repoUrl: "https://github.com/LUDIARS/Nova" },
  { repository: "owner/x", code: "X", project: "エックス", repoUrl: "   " },
].map((event) => ({ event, text: composeProjectCreatedNotice(event) }));

// ---- メンションの崩し方 ----
const mentionSamples = [
  "@everyone 新しい版", "@here", "@Everyone と @HERE", "@everyoneX @heres", "mail@here.example", "<@123> <@!456> <#789> <@&12> <!here>",
  "<:smile:123> <a:x:1> <:9:1> <::>", "<https://example.com>", "a < b", "<", "@", "日本語 @everyone 日本語", "<!channel> <!everyone>", "",
];
out.neutralize = mentionSamples.map((input) => ({ input, output: neutralizePackageUpdateText(input) }));
out.slack_sanitize = mentionSamples.map((input) => ({ input, output: sanitizeSlackMentions(input) }));

// ---- 明示の設定と宛先 ----
const policyRaws = [
  null, "", "not json", "[]", "null", "{}",
  JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "none", subsidiary_ids: [] }),
  JSON.stringify({ enabled: true, hq: false, subsidiary_scope: "selected", subsidiary_ids: [" a ", "b", "a", "", "  "] }),
  JSON.stringify({ enabled: false, hq: true, subsidiary_scope: "all", subsidiary_ids: ["x"] }),
  JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "everyone", subsidiary_ids: [] }),
  JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "operating", subsidiary_ids: [1] }),
  JSON.stringify({ enabled: "yes", hq: true, subsidiary_scope: "none", subsidiary_ids: [] }),
  JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "operating", subsidiary_ids: ["x"], extra: 1 }),
];
out.policy = policyRaws.map((raw) => ({ raw, policy: plain(parseNotificationPolicy(raw)) }));
const hqAll = [{ kind: "cc-channel", target: "" }, { kind: "discord", target: "discord" }, { kind: "slack", target: "slack" }];
out.targets = [];
for (const [hq, projectTargets, workflow, rawPolicy] of [
  [hqAll, [], null, null],
  [hqAll, [{ kind: "discord", target: "discord" }, { kind: "slack", target: "team" }], "revisor", null],
  [[...hqAll, { kind: "cc-channel", target: "" }], [{ kind: "cc-channel", target: "" }], "github", null],
  [hqAll, [{ kind: "slack", target: "team" }], "revisor", policyRaws[6]],
  [hqAll, [{ kind: "slack", target: "team" }], "revisor", policyRaws[7]],
  [hqAll, [{ kind: "slack", target: "team" }], null, policyRaws[8]],
  [hqAll, [], null, "broken"],
  [[], [], "revisor", null],
]) {
  const policy = parseNotificationPolicy(rawPolicy);
  out.targets.push({ hq, projectTargets, workflow, policy: rawPolicy, resolution: plain(resolveDeploymentTargets({ project: "Revisor", hq, projectTargets, workflow, subsidiaries: [], policy })) });
}
const matchRows = [
  { code: "Cc", project: "Concordia", repo_origin: "LUDIARS/Concordia" },
  { code: "Rv", project: "Revisor", repo_origin: "git@github.com:LUDIARS/Revisor.git" },
  { code: "Mm", project: "Memoria", repo_origin: "https://github.com/LUDIARS/Memoria-App/" },
  { code: "Nx", project: "nexus-core", repo_origin: null },
  { code: "revisor", project: "Other", repo_origin: null },
];
out.match = { rows: matchRows, cases: ["Cc", "cc", "concordia", "revisor", "Revisor", "memoria-app", "memoria-server", "memoria", "nexus-core", "nexus", "  Rv  ", "", "   ", "ghost", "ghost-revisor"]
  .map((code) => { const row = matchProjectRow(matchRows, code); return { code, index: row ? matchRows.indexOf(row) : null }; }) };

// ---- 外への送信 (globalThis.fetch を差し替えて記録する) ----
let sent = [];
let fetchRules = [];
const realFetch = globalThis.fetch;
globalThis.fetch = async (input, init = {}) => {
  const url = String(input instanceof URL ? input.href : input);
  const body = init.body ? JSON.parse(init.body) : null;
  if (url.startsWith("https://discord.com/api/v10/channels/")) sent.push({ url, content: body?.content ?? null });
  else if (!url.startsWith("http://127.0.0.1:")) sent.push({ url, body });
  else sent.push({ url });
  for (const rule of fetchRules) {
    const hit = rule.match(url, body);
    if (hit) return new Response(rule.body === undefined || rule.status === 204 ? null : JSON.stringify(rule.body), { status: rule.status ?? 200, headers: { "content-type": "application/json" } });
  }
  return new Response("{}", { status: 404 });
};

const REVISOR_PORT = 43210;
const revisorRules = (listing, changesStatus = 200, changesBody = changesOf(2, "直した\n足した")) => [
  { match: (u) => u === `http://127.0.0.1:${REVISOR_PORT}/v1/repositories`, ...listing },
  { match: (u) => u.startsWith(`http://127.0.0.1:${REVISOR_PORT}/v1/repositories/`), status: changesStatus, body: changesBody },
];
// Revisor の差分の引き方 (TS 版 createDeploymentLookup の changes)
out.changes = [];
{
  const lookup = createDeploymentLookup({
    projects: { findByCode: () => null, list: () => [] },
    subsidiaries: { list: async () => [], listDeployProjects: async () => [], listDeployNotify: async () => [] },
    excubitor: { findService: async () => ({ port: REVISOR_PORT }) },
    hqTargets: () => [],
  });
  const listing = { status: 200, body: { repositories: [{ id: 7, repository: "https://github.com/ludiars/revisor.git" }, { id: "x y", repository: "LUDIARS/Other" }, { repository: "LUDIARS/NoId" }] } };
  for (const [name, rules, repository] of [
    ["numeric id", revisorRules(listing), "LUDIARS/Revisor"],
    ["string id encoded", revisorRules(listing), "git@github.com:LUDIARS/Other.git"],
    ["missing id", revisorRules(listing), "LUDIARS/NoId"],
    ["not listed", revisorRules(listing), "LUDIARS/Ghost"],
    ["listing fails", revisorRules({ status: 500, body: {} }), "LUDIARS/Revisor"],
    ["changes fail", revisorRules(listing, 503), "LUDIARS/Revisor"],
    ["listing without array", revisorRules({ status: 200, body: { repositories: null } }), "LUDIARS/Revisor"],
  ]) {
    sent = [];
    fetchRules = rules;
    let result;
    try { result = await lookup.changes(repository, "0123456789ab", "fedcba987654"); } catch (e) { result = { thrown: errorOf(e) }; }
    out.changes.push({ name, repository, listing: rules[0].body ?? null, listing_status: rules[0].status, changes_status: rules[1].status, requests: sent.map((r) => r.url),
      result: result && !result.thrown ? { pullRequests: result.pullRequests.length, notice: result.notice } : plain(result) });
  }
}

// ---- 3 つの口 (台本) ----
// 設定 (C++ 版のテストは discord_config・slack_config に同じ値を入れる)
const settings = { deploy_channel: "111111111111111111", release_channel: "222222222222222222", discord_webhook: "https://hooks.example/discord", slack_webhook: "https://hooks.example/slack", token: "tok" };
const projectRows = [
  { code: "Rv", project: "Revisor", repo_origin: "LUDIARS/Revisor", deploy_notify: JSON.stringify([{ kind: "slack", target: "team" }, { kind: "discord", target: "discord" }, { kind: "bogus", target: "x" }]), deploy_notification: null, release_notification: null, revisor_workflow: "revisor" },
  { code: "Mm", project: "Memoria", repo_origin: "LUDIARS/Memoria", deploy_notify: "not json", deploy_notification: JSON.stringify({ enabled: false, hq: true, subsidiary_scope: "none", subsidiary_ids: [] }), release_notification: JSON.stringify({ enabled: true, hq: false, subsidiary_scope: "none", subsidiary_ids: [] }), revisor_workflow: null },
  { code: "Ax", project: "Axis", repo_origin: null, deploy_notify: "[]", deploy_notification: JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "none", subsidiary_ids: [] }), release_notification: null, revisor_workflow: null },
];
out.route_settings = { ...settings, projects: projectRows, revisor_port: REVISOR_PORT };
const hqDeploy = () => [
  ...(settings.deploy_channel ? [{ kind: "cc-channel", target: "" }] : []),
  ...(settings.discord_webhook ? [{ kind: "discord", target: "discord" }] : []),
  ...(settings.slack_webhook ? [{ kind: "slack", target: "slack" }] : []),
];
const postChannel = (key, label) => async (content) => {
  const channelId = settings[key];
  if (!channelId) throw new Error(`${label} Discord channel is not configured`);
  const response = await fetch(`https://discord.com/api/v10/channels/${channelId}/messages`, {
    method: "POST", headers: { authorization: "Bot x", "content-type": "application/json" }, body: JSON.stringify({ content, allowed_mentions: { parse: [] } }),
  });
  if (!response.ok) throw new Error(`${label} Discord channel rejected request (${response.status})`);
};
const projectsRepo = {
  findByCode: (code) => projectRows.find((r) => r.code === code) ?? null,
  list: () => projectRows,
  findByRepoOrigin: (origin) => projectRows.find((r) => r.repo_origin && r.repo_origin.toLowerCase() === origin.trim().toLowerCase()) ?? null,
};
const subsidiaries = { list: async () => [], listDeployProjects: async () => [], listDeployNotify: async () => [] };
const routeDb = freshDb();
const deliveryDeploy = createDeploymentDelivery({
  webhookUrl: (name) => (name === "discord" ? settings.discord_webhook || null : name === "slack" ? settings.slack_webhook || null : null),
  postCcChannel: postChannel("deploy_channel", "deployment"),
  decryptBotToken: (v) => v,
  hqBotToken: () => null,
});
const deliveryRelease = createDeploymentDelivery({ webhookUrl: () => null, postCcChannel: postChannel("release_channel", "release"), decryptBotToken: (v) => v, hqBotToken: () => null });
const authorize = (header) => header === settings.token;
const routers = {
  "service-deployed": serviceDeployedRouter({
    ledger: new SqliteDeploymentLedger(dbPort(routeDb)),
    lookup: createDeploymentLookup({ projects: projectsRepo, subsidiaries, excubitor: { findService: async () => ({ port: REVISOR_PORT }) }, hqTargets: hqDeploy }),
    delivery: deliveryDeploy, authorize,
  }),
  "release-published": releasePublishedRouter({
    ledger: new SqliteReleaseNoticeLedger(dbPort(routeDb)),
    lookup: createReleaseNoticeLookup({ projects: projectsRepo, subsidiaries, hqTargets: () => (settings.release_channel ? [{ kind: "cc-channel", target: "" }] : []) }),
    delivery: deliveryRelease, authorize,
  }),
  "package-updates": packageUpdatesRouter({
    ledger: new SqlitePackageUpdateLedger(dbPort(routeDb)),
    configured: () => Boolean(settings.deploy_channel),
    post: (content) => deliveryDeploy.ccChannel(content),
    authorize,
  }),
};
async function callRoute(name, header, body) {
  const entry = routers[name].routes.find((r) => r.method === "POST" && r.path === "/");
  const c = {
    req: { header: (n) => (n === "x-excubitor-token" ? header : undefined), json: async () => { if (body === "<invalid>") throw new Error("bad json"); return body; } },
    json: (payload, status = 200) => ({ status, body: plain(payload) }),
  };
  try { return await entry.handler(c); } catch (e) { return { status: 500, thrown: errorOf(e) }; }
}
// 失敗の作り方: Discord の REST は本文に FAIL を含むと 500、webhook は fail_hosts の URL なら 500
const failing = { hosts: new Set(), discord: true };
const baseRules = () => [
  { match: (u, b) => u.startsWith("https://discord.com/") && failing.discord && String(b?.content ?? "").includes("FAIL"), status: 500, body: { message: "boom" } },
  { match: (u) => u.startsWith("https://discord.com/"), status: 200, body: { id: "1" } },
  { match: (u) => failing.hosts.has(u), status: 500, body: {} },
  { match: (u) => u.startsWith("https://hooks.example/"), status: 204 },
  ...revisorRules({ status: 200, body: { repositories: [{ id: 7, repository: "LUDIARS/Revisor" }] } }),
];
const steps = [
  // service-deployed
  ["service-deployed", "wrong", deployEvent(), {}],
  ["service-deployed", undefined, deployEvent(), {}],
  ["service-deployed", "tok", "<invalid>", {}],
  ["service-deployed", "tok", { ...deployEvent(), extra: 1 }, {}],
  ["service-deployed", "tok", deployEvent({ code: "   " }), {}],
  ["service-deployed", "tok", deployEvent({ previousHash: " abc12 " }), {}],
  ["service-deployed", "tok", deployEvent({ startedAt: "2026-12-14 03:00:00" }), {}],
  ["service-deployed", "tok", deployEvent({ startedAt: "2026-12-14T03:00:00+09:00" }), {}],
  ["service-deployed", "tok", deployEvent({ restartCount: 1.5 }), {}],
  ["service-deployed", "tok", deployEvent({ restartCount: -1 }), {}],
  ["service-deployed", "tok", deployEvent({ code: "x".repeat(33) }), {}],
  ["service-deployed", "tok", deployEvent({ code: "  revisor  ", version: " 1.4.2 " }), { slack_fail: true }],
  ["service-deployed", "tok", deployEvent({ code: "revisor" }), {}],
  ["service-deployed", "tok", deployEvent({ code: "ghost", currentHash: "1111111aaaa" }), {}],
  ["service-deployed", "tok", deployEvent({ code: "Mm", currentHash: "2222222bbbb" }), {}],
  ["service-deployed", "tok", deployEvent({ code: "axis", currentHash: "3333333cccc", version: "FAIL" }), {}],
  ["service-deployed", "tok", deployEvent({ code: "Rv", currentHash: "4444444dddd", startedAt: "2026-12-14T03:00:00.123Z" }), { no_channel: true }],
  // release-published
  ["release-published", "nope", releaseEvent(), {}],
  ["release-published", "tok", { ...releaseEvent(), kind: "patch" }, {}],
  ["release-published", "tok", { ...releaseEvent(), releaseUrl: "not a url" }, {}],
  ["release-published", "tok", { ...releaseEvent(), notice: "x".repeat(20001) }, {}],
  ["release-published", "tok", (() => { const e = releaseEvent(); delete e.previousTag; return e; })(), {}],
  ["release-published", "tok", releaseEvent({ repository: "ludiars/revisor " }), {}],
  ["release-published", "tok", releaseEvent({ repository: "ludiars/revisor " }), {}],
  ["release-published", "tok", releaseEvent({ repository: "LUDIARS/Memoria", tag: "v2.0.0" }), {}],
  ["release-published", "tok", releaseEvent({ repository: "LUDIARS/Unknown", tag: "v0.1.0", title: "FAIL" }), {}],
  ["release-published", "tok", releaseEvent({ repository: "LUDIARS/Unknown", tag: "v0.2.0" }), { no_release_channel: true }],
  // package-updates
  ["package-updates", "bad", { source: "ergo-watch", runId: "r1", messages: [{ text: "a", private: false }] }, {}],
  ["package-updates", "tok", { source: "other", runId: "r1", messages: [{ text: "a", private: false }] }, {}],
  ["package-updates", "tok", { source: "ergo-watch", runId: "r1", messages: [] }, {}],
  ["package-updates", "tok", { source: "ergo-watch", runId: "r1", messages: [{ text: "x".repeat(1901), private: false }] }, {}],
  ["package-updates", "tok", { source: "ergo-watch", runId: "", messages: [{ text: "a", private: false }] }, {}],
  ["package-updates", "tok", { source: "ergo-watch", runId: "r1", messages: [{ text: "a", private: "no" }] }, {}],
  ["package-updates", "tok", { source: "ergo-watch", runId: "r1", messages: [{ text: "a", private: false }] }, { no_channel: true }],
  ["package-updates", "tok", { source: "ergo-watch", runId: "r1", messages: [{ text: "@everyone 更新 <@1>", private: false }, { text: "FAIL 2 本目", private: true }, { text: "3 本目", private: false }] }, {}],
  ["package-updates", "tok", { source: "ergo-watch", runId: "r1", messages: [{ text: "@everyone 更新 <@1>", private: false }, { text: "FAIL 2 本目", private: true }, { text: "3 本目", private: false }] }, { discord_ok: true }],
  ["package-updates", "tok", { source: "ergo-watch", runId: "r1", messages: [{ text: "@everyone 更新 <@1>", private: false }, { text: "FAIL 2 本目", private: true }, { text: "3 本目", private: false }] }, {}],
];
out.routes = [];
for (const [name, header, body, opts] of steps) {
  sent = [];
  fetchRules = baseRules();
  failing.hosts = new Set(opts.slack_fail ? [settings.slack_webhook] : []);
  failing.discord = !opts.discord_ok;
  const saved = { ...settings };
  if (opts.no_channel) settings.deploy_channel = "";
  if (opts.no_release_channel) settings.release_channel = "";
  NOW_MS += 1000;
  const result = await callRoute(name, header, body);
  Object.assign(settings, saved);
  out.routes.push({ route: name, header: header ?? null, body, opts, status: result.status, response: result.body ?? null, thrown: result.thrown ?? null, sent });
}

// ---- 新規プロジェクトの控え ----
out.project_notice = [];
{
  const raw = freshDb();
  const ledger = new SqliteProjectNoticeLedger(dbPort(raw));
  const posted = [];
  let fail = false;
  const delivery = createProjectNoticeDelivery(async (content) => { if (fail) throw new Error("release Discord channel rejected request (500)"); posted.push(content); });
  const nova = { repository: "LUDIARS/Nova", code: "Nv", project: "Nova", repoUrl: "https://github.com/LUDIARS/Nova" };
  const script = [
    ["arm", nova], ["arm", nova], ["pushed", "LUDIARS/Nova", true], ["pushed", "LUDIARS/Nova", true], ["pushed", "LUDIARS/Ghost", true],
    ["arm", { repository: "o/a", code: "A", project: "A", repoUrl: "u" }], ["pushed", "o/a", false], ["pushed", "o/a", true],
    ["arm", { repository: "o/b", code: "B", project: "B", repoUrl: "" }], ["fail"], ["pushed", "o/b", true], ["pushed", "o/b", true],
  ];
  for (const step of script) {
    NOW_MS += 1000;
    if (step[0] === "arm") out.project_notice.push({ op: "arm", event: step[1], result: await ledger.arm(step[1], NOW_MS) });
    else if (step[0] === "fail") { fail = true; out.project_notice.push({ op: "fail" }); }
    else {
      posted.length = 0;
      const outcome = await handleProjectPushed({ repository: step[1], ledger, channelConfigured: step[2], delivery, now: NOW_MS });
      out.project_notice.push({ op: "pushed", repository: step[1], configured: step[2], outcome: plain(outcome), posted: [...posted] });
    }
  }
  out.project_notice_rows = raw.prepare("SELECT repository, code, project, repo_url, notified_at IS NOT NULL AS notified FROM project_notice_ledger ORDER BY repository").all().map((r) => ({ ...r }));
}

// ---- Cc 自身の配備 ----
out.self_deployment = [];
for (const [current, previous] of [
  [null, "abcdef1"], ["abcdef123456", null], ["abc", "abcdef1"], ["abcdef1", "abc12"], ["abcdef123456", "abcdef1"], ["abcdef1", "abcdef123456"],
  ["  abcdef123456  ", " 1234567 "], ["1234567890ab", "abcdef123456"], ["", ""],
]) {
  let handled = null;
  const reported = await reportSelfDeployment({ currentHash: current, previousHash: previous, version: "2.0.0", startedAt: "2026-12-14T03:00:15.000Z", handle: async (e) => { handled = e; } });
  out.self_deployment.push({ current, previous, reported, event: plain(handled) });
}
{
  // 台帳の最後の版 (受けた順で最後)
  const raw = freshDb();
  const ledger = new SqliteDeploymentLedger(dbPort(raw));
  const log = [];
  for (const [code, hash] of [["concordia", "aaaaaaa1"], ["revisor", "bbbbbbb1"], ["concordia", "aaaaaaa2"], ["concordia", "aaaaaaa1"]]) {
    NOW_MS += 1000;
    log.push({ code, hash, claimed: await ledger.claim(code, hash), latest: await ledger.latestHash("concordia") });
  }
  log.push({ code: "ghost", latest: await ledger.latestHash("ghost") });
  out.deployment_ledger = log;
}

// ---- checkout 前進の deploy ----
const root = mkdtempSync(join(tmpdir(), "cc-p7g-"));
for (const dir of ["Revisor/.git", "Memoria/.git", "develop/Nova/.git", "NoGit"]) mkdirSync(join(root, dir), { recursive: true });
const replaceRoot = (v) => JSON.parse(JSON.stringify(v ?? null).split(root).join("<ROOT>"));
out.checkout_deploy = [];
{
  const scenarios = [
    { name: "no repository", input: { repository: null, sha: null } },
    { name: "unsafe origin", input: { repository: "../etc", sha: null } },
    { name: "unsafe drive", input: { repository: "C:/Windows", sha: null } },
    { name: "unsafe name", input: { repository: "owner/..", sha: null } },
    { name: "no service", input: { repository: "LUDIARS/Tool", sha: "abc1234" } },
    { name: "service lookup throws", input: { repository: "LUDIARS/Boom", sha: null } },
    { name: "no main clone", input: { repository: "Nova", sha: null } },
    { name: "no main clone (no .git)", input: { repository: "NoGit", sha: null } },
    { name: "deployed with build", input: { repository: "LUDIARS/Revisor", sha: "0123456789abcdef0123" } },
    { name: "deployed without build", input: { repository: "Memoria", sha: null }, build: { ok: true, ran: false } },
    { name: "claim conflict", input: { repository: "LUDIARS/Revisor", sha: "1111111" }, holder: { service: "revisor", session: "s-human" } },
    { name: "build fails", input: { repository: "LUDIARS/Revisor", sha: null }, build: { ok: false, ran: true, error: "npm run build failed: tsc error" } },
    { name: "build fails without error", input: { repository: "LUDIARS/Revisor", sha: null }, build: { ok: false, ran: true } },
    { name: "restart not ok with stderr", input: { repository: "LUDIARS/Revisor", sha: null }, control: { ok: false, stderr: `  ${"e".repeat(600)}  `, exit_code: 1 } },
    { name: "restart not ok without stderr", input: { repository: "LUDIARS/Revisor", sha: null }, control: { ok: false, stderr: "   ", exit_code: 3 } },
    { name: "restart not ok without exit code", input: { repository: "LUDIARS/Revisor", sha: null }, control: { ok: false } },
    { name: "restart throws", input: { repository: "LUDIARS/Revisor", sha: null }, control: "throw" },
  ];
  for (const scenario of scenarios) {
    const raw = freshDb();
    const claims = new TestingClaimsRepo(dbPort(raw));
    const N = Math.floor(NOW_MS / 1000);
    if (scenario.holder) await claims.claim({ service: scenario.holder.service, session_id: scenario.holder.session, branch: null, note: "手で確認中", now: N });
    const calls = [];
    const deps = {
      resolveServiceCode: async (repoName) => {
        calls.push(`resolve:${repoName}`);
        if (repoName === "Boom") throw new Error("excubitor down");
        return { Revisor: "revisor", Memoria: "memoria-server", Nova: "nova", NoGit: "nogit" }[repoName] ?? null;
      },
      resolveWorkspaceRoots: () => [root],
      excubitor: {
        control: async (code, action) => {
          calls.push(`${action}:${code}`);
          if (scenario.control === "throw") throw new Error("Excubitor unreachable");
          return scenario.control ?? { ok: true, exit_code: 0, stderr: "" };
        },
      },
      claims,
      build: async (path) => { calls.push(`build:${path}`); return scenario.build ?? { ok: true, ran: true }; },
      now: () => NOW_MS,
    };
    const claimNotes = [];
    const origClaim = claims.claim.bind(claims);
    claims.claim = async (input) => { claimNotes.push({ service: input.service, session: input.session_id, note: input.note ?? null }); return origClaim(input); };
    const outcome = await deployAfterCheckoutPublish(deps, scenario.input);
    const active = (await claims.listActive(N)).map((c) => ({ service: c.service, session_id: c.session_id }));
    out.checkout_deploy.push(replaceRoot({ name: scenario.name, input: scenario.input, build: scenario.build ?? null, control: scenario.control ?? null, holder: scenario.holder ?? null,
      outcome, text: describeDeployOutcome(outcome), calls, claims: claimNotes, active_after: active }));
  }
}
out.claim_session = DEPLOY_CLAIM_SESSION_ID;

// ---- 知らせの重複の抑止 (watch.ts) ----
{
  const resolved = [];
  const handle = startCheckoutPublishedDeployWatch({
    resolveServiceCode: async (repoName) => { resolved.push(repoName); return null; },
    resolveWorkspaceRoots: () => [],
    excubitor: { control: async () => ({ ok: true }) },
    claims: new TestingClaimsRepo(dbPort(freshDb())),
    now: () => NOW_MS,
  });
  const base = Date.parse("2026-12-14T04:00:00.000Z");
  const notices = [
    [0, "checkout_published: LUDIARS/Revisor#12 を abc1234 へ前進させました"],
    [1000, "checkout_published: LUDIARS/Revisor#12 を abc1234 へ前進させました"],
    [2000, "checkout_published: LUDIARS/Revisor#13 を def5678 へ前進させました"],
    [3000, "checkout_publish_skipped: LUDIARS/Revisor#14"],
    [4000, "本体 checkout を LUDIARS/Memoria#3 へ前進させました"],
    [5000, "本体 checkout を LUDIARS/Memoria#3 へ前進させました"],
    [6000, "checkout_published: Nova の checkout を前進させました"],
    [7000, "checkout_published: Nova の checkout を前進させました"],
    [8000, "審査が終わりました"],
    [599_000, "checkout_published: LUDIARS/Revisor#12 を abc1234 へ前進させました"],
    [601_000, "checkout_published: LUDIARS/Revisor#12 を abc1234 へ前進させました"],
    [602_000, "checkout_published: LUDIARS/Revisor#12 を abc1234 へ前進させました"],
    [603_000, "checkout_published: other/Revisor 9abcdef0 前進"],
  ];
  out.watch = [];
  for (const [offset, text] of notices) {
    NOW_MS = base + offset;
    const before = resolved.length;
    eventBus.emit({ type: "session.inject", source: "revisor", target_session_id: "s-x", text, ts: NOW_MS });
    await sleep(20);
    out.watch.push({ offset, text, accepted: resolved.length > before, resolved: resolved.slice(before) });
  }
  handle.stop();
}

rmSync(root, { recursive: true, force: true });
globalThis.fetch = realFetch;
process.stdout.write(`${JSON.stringify(out, null, 2)}\n`);
