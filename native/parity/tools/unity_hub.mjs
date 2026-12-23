// GLab-UnityHub (src/glab-unity-hub) の期待値を TS 版で書き出す (計画の決定 67)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/unity_hub.mjs > native/parity/fixtures/unity_hub.json
// 動かすのは TS 版そのもの: 規約・場所の判定・設定・メソッド・接続の進行・トークンのコマンドと、Notion・Praeforma・Actio・gh の口。
// 上流は段ごとに決めた答えを返す偽物で、尋ねた中身を asked に残す。Discord は GuildPort の高さの偽物 (REST の形は C++ 側だけで確かめる)。
import crypto from "node:crypto";
import { readFileSync } from "node:fs";
import { register, syncBuiltinESMExports } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
let sequence = 0;
crypto.randomUUID = () => `00000000-0000-4000-8000-${String(++sequence).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const load = (path) => import(new URL(path, new URL("../../../src/", import.meta.url)).href);
const hub = (path) => load(`glab-unity-hub/${path}.ts`);
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { parseFrame, HubError } = await hub("domain/protocol");
const { checkPayload, HUB_METHODS } = await hub("domain/methods");
const { evaluateGeo, isLoopbackAddress, maskIp, parseAllowedCountries, parseGeoPolicy } = await hub("domain/geo-policy");
const { normalizeLabel, hashToken, isWellFormedToken } = await hub("domain/token-policy");
const { checkReport, composeIssueBody, safeLabels } = await hub("domain/melpomene-report");
const { buildFragmentContent, pullRequestForSpecDraft, specDraftComment, specSourceEventId } = await hub("domain/spec-draft");
const { resolveGlabUnityHubConfig } = await hub("adapters/hub-config");
const { GLAB_UNITY_HUB_MIGRATIONS } = await hub("adapters/hub-db");
const { SqliteGlabUnityStore } = await hub("adapters/sqlite-store");
const { GlabUnityHubRetentionRepo } = await hub("adapters/retention-repo");
const { NotionBoardClient } = await hub("adapters/notion-boards");
const { LoopbackServiceHttp } = await hub("adapters/service-http");
const { BreviariumClient } = await hub("adapters/breviarium-client");
const { PraeformaSpecClient } = await hub("adapters/praeforma-specs");
const { GhCliIssues } = await hub("adapters/github-cli");
const { ActioSprintClient } = await hub("adapters/actio-sprints");
const { GlabUnityTokenService } = await hub("application/token-service");
const { HubAuthenticator, bearerToken } = await hub("application/authenticate");
const { GeoGuard } = await hub("application/geo-guard");
const { ConnectionRegistry } = await hub("application/connection-registry");
const { HubSession } = await hub("application/hub-session");
const { HubDiscordService } = await hub("application/discord-service");
const { HubSprintService } = await hub("application/sprint-service");
const { HubCalliopeService } = await hub("application/calliope-service");
const { HubSpecDraftService } = await hub("application/spec-draft-service");
const { HubMelpomeneService } = await hub("application/melpomene-service");
const { MelpomeneHttpEndpoint } = await hub("application/melpomene-http");
const { createMethodHandlers } = await hub("application/method-router");
const { issueReply, listReply, revokeReply } = await load("discord/commands/glab-unity-token.ts");
const { SIDE_STORE_RETENTION_DAYS } = await load("retention/side-store-retention.ts");

const attempt = (run) => { try { return { value: run() }; } catch { return { throws: true }; } };
const out = {};

//---- 純関数

const T43 = "A".repeat(43);
out.frames = [
  "{", "[]", "1", "{}", '{"v":2,"id":"a"}', '{"v":1}', '{"v":1,"id":"a","type":3}', '{"v":1,"id":"a","type":"hub.whoami"}', '{"v":1.0,"id":"a:b.c-d_1","type":"hub.whoami","payload":{"x":1}}',
  '{"v":1,"id":"a b","type":"hub.whoami"}', '{"v":1,"id":5,"type":"hub.whoami"}', '{"v":1,"id":"a","type":"hub.whoami","payload":null}', '{"v":1,"id":"a","type":"hub.whoami","payload":[]}',
  '{"v":1,"id":"a","type":"hub"}', '{"v":1,"id":"a","type":"Hub.whoami"}', '{"v":1,"id":"a","type":"a.b.c.d"}', '{"v":1,"id":"a","type":"a.b.c.d.e"}', '{"v":1,"id":"a","type":"a..b"}', '{"v":1,"id":"a","type":"a1.b2"}',
  '{"v":1,"id":"a","type":"1a.b"}', '{"v":1,"type":"auth","payload":{"token":"x"}}', '{"v":1,"id":"q","type":"auth","payload":{"token":"x"}}', '{"v":1,"id":"q","type":"auth","payload":{"token":""}}', '{"v":1,"type":"auth"}',
  JSON.stringify({ v: 1, id: "x".repeat(128), type: "hub.whoami" }), JSON.stringify({ v: 1, id: "x".repeat(129), type: "hub.whoami" }), JSON.stringify({ v: 1, id: "a", type: "a.b", payload: { t: "あ".repeat(21900) } }),
].map((text) => {
  const f = parseFrame(text);
  return { text, kind: f.kind, id: f.kind === "request" ? f.request.id : f.kind === "auth" ? f.auth.id : f.id,
    detail: f.kind === "request" ? { type: f.request.type, payload: f.request.payload } : f.kind === "auth" ? f.auth.token : f.message };
});

const C = "123456789012345678";
const payloads = {
  "hub.whoami": [{}, { x: 1 }],
  "discord.messages.list": [{ channelId: C }, { channelId: C, before: C, limit: 50 }, { channelId: C, limit: 0 }, { channelId: C, limit: 51 }, { channelId: C, limit: 1.5 }, { channelId: "abc" }, { channelId: "1234" }, {}, { channelId: C, extra: 1 }, { channelId: 5 }],
  "discord.messages.post": [{ channelId: C, content: "" }, { channelId: C, content: "x".repeat(2000) }, { channelId: C, content: "😀".repeat(1001) }, { channelId: C, content: " " }, { channelId: C, content: "x", replyTo: "z" }],
  "discord.reactions.add": [{ channelId: C, messageId: C, emoji: " 👍 " }, { channelId: C, messageId: C, emoji: "  " }],
  "discord.subscribe": [{ channelId: C }, null],
  "breviarium.snapshot": [{}, { project: " A-1.b_c " }, { project: "a b" }, { project: "" }, { project: "x".repeat(65) }],
  "notion.board.query": [{ boardId: " b " }, { boardId: "b", cursor: "" }],
  "notion.board.update": [{ boardId: "b", pageId: "p", due: null }, { boardId: "b", pageId: "p", due: "2026-12-24" }, { boardId: "b", pageId: "p", due: "2026-12-24T10:00:00+09:00" }, { boardId: "b", pageId: "p", due: "2026-12-24x" }, { boardId: "b", pageId: "p", due: "2026-12-24T\n" }, { boardId: "b", pageId: "p", due: "26-12-24" }, { boardId: "b", pageId: "p", title: "", status: "" }],
  "notion.board.create": [{ boardId: "b", title: "t", status: "s" }, { boardId: "b" }],
  "melpomene.report": [{ title: " t ", body: "", repo: "a/b", labels: [" x "] }, { title: "t", body: "b", repo: "ab" }, { title: "t", body: "b", repo: "a/b", labels: [""] }, { title: "t", body: "b", repo: "a/b", labels: Array(11).fill("a") }, { title: "t", body: "b", repo: "a/b", logs: [] }],
  "sprint.tasks.update": [{ taskId: "t", status: "done" }, { taskId: "t", status: "closed" }],
  "spec.review": [{ id: "x", decision: "accept", comment: "" }, { id: "x", decision: "maybe" }, { id: "x", decision: "reject", comment: "x".repeat(2001) }],
};
out.methods = HUB_METHODS;
out.payloads = Object.entries(payloads).flatMap(([method, list]) => list.map((payload) => {
  const r = checkPayload(method, payload);
  return { method, payload, ...(r.ok ? { value: r.payload } : { message: r.message }) };
}));

const geoCases = [];
for (const policy of ["block", "monitor"]) {
  for (const [cfCountry, cfConnectingIp, remoteAddress] of [["JP", "203.0.113.9", "127.0.0.1"], [" jp ", null, "10.0.0.1"], ["US", "2001:db8:1:2::3", "127.0.0.1"], ["T1", null, null], ["XX", "", "::1"], [null, "203.0.113.9", "127.0.0.1"],
    [null, null, "127.0.0.1"], [null, null, "::ffff:127.0.0.1"], [null, null, "::1"], [null, null, "192.0.2.5"], [" ", " ", "[::1]"], [null, null, null], ["", null, "fe80::1"], ["KR", "garbage", null]]) {
    const input = { cfCountry, cfConnectingIp, remoteAddress, allowedCountries: ["JP", "kr"], policy };
    geoCases.push({ input, verdict: evaluateGeo(input) });
  }
}
out.geo = geoCases;
out.addresses = [null, "", "127.0.0.1", "127.1", "1.2.3.4", "::FFFF:1.2.3.4", "[2001:db8::1]", "::1", "::", "host", "1.2.3.4567"].map((text) => ({ text, loopback: isLoopbackAddress(text), masked: maskIp(text) }));
out.countries = ["", "JP", "jp, us;kr", "us,US T1 xx\tde", "japan"].map((text) => ({ text, list: parseAllowedCountries(text) }));
out.policies = ["", "monitor", " MONITOR ", "block", "off"].map((text) => ({ text, policy: parseGeoPolicy(text) }));
out.labels = [null, "", "  ", " 自宅PC ", "a\u0001b\u007f\n", "x".repeat(70), "😀".repeat(40)].map((text) => ({ text, label: normalizeLabel(text) }));
out.bearers = [null, "", "Bearer x", "bearer   x  ", "Bearer", "Bearer ", "Bearer a b", "Basic x", "Bearerx"].map((text) => ({ text, token: bearerToken(text ?? undefined) }));
out.tokens = [`glu_${T43}`, `glu_${T43}A`, `glu_${"A".repeat(42)}+`, "x"].map((text) => ({ text, ok: isWellFormedToken(text), hash: hashToken(text) }));

const report = { title: " クラッシュ ", body: " 本文 | a ", repo: " ludiars/CookieClicker ", category: "b|c", priority: "高\n低", labels: ["bug", "bug", "a,b", " ui "] };
const log = (contentBase64, name = "a.log") => ({ ...report, logs: [{ name, contentBase64 }] });
out.reports = [report, { ...report, body: "  ", category: "", priority: undefined }, { ...report, repo: "x/y" }, { ...report, repo: "xy" }, { ...report, repo: "a/b/c" }, { title: "" }, null, [], { ...report, extra: 1 },
  log("44GC"), log("YQ=="), log("YQ"), log("YWI="), log("YW\nJj\t"), log("YWJjZ"), log(""), log("a!"), log("YQ", "あ.log"), log("YQ", "x".repeat(101)), { ...report, logs: Array(9).fill({ name: "a", contentBase64: "" }) }].map((value) => {
  const r = checkReport(value, ["LUDIARS/cookieclicker"]);
  if (!r.ok) return { value: value ?? null, code: r.code, message: r.message };
  const logs = r.logs.map((l) => ({ name: l.name, url: `https://cdn/${l.name}` }));
  return { value, title: r.report.title, repo: r.report.repo, labels: safeLabels(r.report.labels), logs: r.logs.map((l) => ({ name: l.name, base64: l.content.toString("base64") })),
    body: composeIssueBody({ report: r.report, reporterName: "ね|こ", reporterDiscordUserId: "5", logUrls: logs }) };
});

const specRepos = [{ repo: "LUDIARS/CookieClicker", project: "CookieClicker", praeformaProjectId: "pf-1" }];
const pr = { number: 7, title: "直す", html_url: "https://github.com/LUDIARS/CookieClicker/pull/7", draft: true, head: { sha: "ABCDEF0123456789abcdef" } };
out.pull_requests = [["ludiars/cookieclicker", { action: "opened", pull_request: pr }], ["LUDIARS/CookieClicker", { action: "synchronize", pull_request: { ...pr, title: undefined, draft: "x" } }], ["LUDIARS/Other", { action: "opened", pull_request: pr }],
  ["LUDIARS/CookieClicker", { action: "closed", pull_request: pr }], ["LUDIARS/CookieClicker", { action: "opened" }], ["LUDIARS/CookieClicker", null], ["LUDIARS/CookieClicker", { action: "opened", pull_request: { ...pr, number: 0 } }],
  ["LUDIARS/CookieClicker", { action: "opened", pull_request: { ...pr, number: "7" } }], ["LUDIARS/CookieClicker", { action: "reopened", pull_request: { ...pr, head: { sha: "xyz" } } }],
  ["LUDIARS/CookieClicker", { action: "ready_for_review", pull_request: { ...pr, html_url: "https://evil.example/" } }], ["LUDIARS/CookieClicker", { action: "ready_for_review", pull_request: { ...pr, title: "長".repeat(300) } }]].map(([repo, payload]) => {
  const event = pullRequestForSpecDraft(repo, payload, specRepos);
  return { repo, payload, event, event_id: event && specSourceEventId(event), fragment: event && buildFragmentContent(event, "diff --git a b\n+あ") };
});
const longPr = pullRequestForSpecDraft("LUDIARS/CookieClicker", { action: "opened", pull_request: pr }, specRepos);
out.long_fragment = { tail: buildFragmentContent(longPr, "あ".repeat(100_050)).slice(-60), length: buildFragmentContent(longPr, "あ".repeat(100_050)).length };
out.comments = [[null, false], [null, true], ["https://pf/x", true]].map(([link, prepared]) => ({ link, prepared, text: specDraftComment({ link, reconstructionPrepared: prepared }) }));

//---- 設定

const example = JSON.parse(readFileSync(new URL("../../../concordia.config.example.json", import.meta.url), "utf8")).glabUnityHub;
const board = example.notionBoards[0];
out.config = [
  [{}, {}], [example, {}], [example, { GLAB_UNITY_HUB_GUILD_ID: "333333", GLAB_UNITY_HUB_PORT: "17400", GLAB_UNITY_HUB_ALLOWED_COUNTRIES: "us jp", GLAB_UNITY_HUB_GEO_POLICY: "monitor", GLAB_UNITY_HUB_DB_PATH: "/x/h.sqlite" }],
  [{ port: 80, geoPolicy: "monitor", allowedCountries: ["us"] }, { GLAB_UNITY_HUB_GUILD_ID: "abc", GLAB_UNITY_HUB_PORT: "0", CONCORDIA_DB_PATH: "/data/cc.db" }], [{ port: 80 }, { GLAB_UNITY_HUB_PORT: "70000" }], [null, {}],
  [{ guildId: "x" }, {}], [{ port: 0 }, {}], [{ extra: 1 }, {}], [{ geoPolicy: "off" }, {}], [{ projects: [{ code: "A" }] }, {}], [{ projects: [{ code: "a b" }] }, {}], [{ melpomeneRepos: ["a"] }, {}], [{ actioUsers: { x: "y" } }, {}],
  [{ actioWebUrl: "nope" }, {}], [{ notionBoards: [{ ...board, properties: { title: "T", status: "S" } }] }, {}], [{ notionBoards: [{ ...board, credentialKey: "a.b" }] }, {}], [{ notionBoards: Array(21).fill(board) }, {}], [{ allowedCountries: ["jpn"] }, {}],
].map(([section, env]) => {
  const r = attempt(() => resolveGlabUnityHubConfig(section, env, "/work"));
  if (r.throws) return { section, env, throws: true };
  const { host: _host, publicHostname: _public, ...value } = r.value;
  value.projects = value.projects.map(({ code, breviariumProject, actioProject }) => ({ code, breviariumProject, actioProject }));
  return { section, env, value };
});

//---- 流れ。1 つの DB と時計で順に進める

let now = Date.parse("2026-12-24T00:00:00.000Z");
const clock = { now: () => new Date(now) };
Date.now = () => now;
const { raw, db } = await openTsDb(load);
for (const migration of GLAB_UNITY_HUB_MIGRATIONS) await migration.up(db);
const TABLES = ["glab_unity_tokens", "glab_unity_audit", "glab_unity_calliope", "glab_unity_spec_jobs", "glab_unity_spec_drafts"];
out.tables = Object.fromEntries(TABLES.map((name) => [name, tableColumns(raw, name)]));
const store = new SqliteGlabUnityStore({ ...db, close: async () => {} }, { clock: clock.now });

const GLAB = "222222222222222222";
const ALICE = "111111111111111111";
const BOB = "333333333333333333";
const CAROL = "444444444444444444";
const OPEN = "500000000000000001";
const READONLY = "500000000000000002";
const HIDDEN = "500000000000000003";
const all = { view: true, readHistory: true, send: true, react: true };
const none = { view: false, readHistory: false, send: false, react: false };
const world = {
  guild: GLAB, users: { alice: ALICE, bob: BOB, carol: CAROL },
  members: { [ALICE]: "ありす", [BOB]: "bob" },
  channels: [{ id: OPEN, name: "general", parentId: null, kind: "text" }, { id: READONLY, name: "news", parentId: "9", kind: "announcement" }, { id: HIDDEN, name: "secret", parentId: null, kind: "thread" }],
  access: { [OPEN]: all, [READONLY]: { ...all, send: false, react: false }, [HIDDEN]: none },
  messages: [{ id: "600000000000000001", authorName: "ありす", content: "やあ", createdAt: "2026-12-24T00:00:00.000Z", attachments: [] }],
  services: { breviarium: 7001, praeforma: 7002 },
  bindings: { CookieClicker: { repoPath: "/r", project: "CookieClicker", projectId: "ap-1", ownerId: "o", teamId: "team-1" }, Second: { repoPath: "/s", project: "SecondActio", projectId: "ap-2", ownerId: "o" } },
  env: { CC_NOTION_TOKEN_GLAB_1: " secret " },
  section: {
    guildId: GLAB, port: 17400, bugReportChannelId: OPEN, notifyUserId: CAROL,
    notionBoards: [{ id: "tasks", name: "タスク", dataSourceId: "AAAA-bbbb", credentialKey: "glab-1", properties: { title: "Name", status: "Status", statusType: "status", assignees: "Who", due: "Due" } },
      { id: "plain", name: "素のボード", dataSourceId: "cccccccc", credentialKey: "none", properties: { title: "T", status: "S", statusType: "select" } }],
    melpomeneRepos: ["LUDIARS/CookieClicker"], specRepos,
    projects: [{ code: "CookieClicker", breviariumProject: "cc" }, { code: "Second", actioProject: "SecondActio" }, { code: "Unbound" }],
    actioUsers: { [ALICE]: "actio-alice" }, actioWebUrl: "https://actio.example/", praeformaWebUrl: "https://pf.example//",
  },
};
out.world = world;
const config = resolveGlabUnityHubConfig(world.section, {}, "/work");

let upstream = {};
let asked = [];
const answer = (key) => {
  const found = upstream[key];
  if (found === undefined) throw new Error("unreachable");
  return structuredClone(found);
};
const fetchImpl = async (url, init) => {
  const headers = Object.fromEntries(Object.entries(init.headers).map(([k, v]) => [k.toLowerCase(), v]).filter(([k]) => ["authorization", "notion-version", "origin"].includes(k)));
  asked.push({ http: `${init.method} ${url}`, headers, body: init.body ? JSON.parse(init.body) : null });
  const found = answer(`${init.method} ${url}`);
  return new Response(typeof found.body === "string" ? found.body : JSON.stringify(found.body ?? {}), { status: found.status ?? 200 });
};
const runner = { async run(args) {
  const at = args.indexOf("--body-file");
  const body = at < 0 ? null : readFileSync(args[at + 1], "utf8");
  const shown = args.map((arg, i) => (at >= 0 && i === at + 1 ? "<file>" : arg));
  asked.push({ gh: shown, body });
  return answer(`gh ${shown.join(" ")}`);
} };
const transport = { async request(binding, method, path, body) {
  asked.push({ actio: `${binding.projectId} ${method} ${path}`, body: body ?? null });
  return answer(`actio ${binding.projectId} ${method} ${path}`);
} };
const catalog = { async findService(code) { return world.services[code] === undefined ? null : { code, state: "running", port: world.services[code] }; } };
let discordDown = false;
const members = { ...world.members };
const up = () => { if (discordDown) throw new HubError("upstream_unavailable", "Discord is unavailable"); };
const discord = {
  async member(id) { up(); return members[id] === undefined ? null : { discordUserId: id, displayName: members[id], avatarUrl: `https://cdn/${id}` }; },
  async listChannels() { up(); return structuredClone(world.channels); },
  async access(user, channel) { up(); return world.access[channel] ? structuredClone(members[user] === undefined ? none : world.access[channel]) : null; },
  async listMessages(channel, input) { asked.push({ discord: "messages", channel, before: input.before ?? null, limit: input.limit }); return structuredClone(world.messages); },
  async postAs(member, channel, input) { asked.push({ discord: "post", member: member.discordUserId, channel, content: input.content, replyTo: input.replyTo ?? null }); return { messageId: "700" }; },
  async react(channel, message, emoji) { asked.push({ discord: "react", channel, message, emoji }); },
  async uploadLogs({ title, reporter, files }) {
    asked.push({ discord: "logs", title, member: reporter.discordUserId, files: files.map((f) => ({ name: f.name, base64: f.content.toString("base64") })) });
    return files.map((f) => ({ name: f.name, url: `https://cdn/${f.name}` }));
  },
  async notify(input) {
    asked.push({ discord: "overseas", label: input.tokenLabel, user: input.discordUserId, country: input.country, ip: input.maskedIp, policy: input.policy, blocked: input.blocked });
    if (discordDown) throw new Error("down");
  },
};

const http = new LoopbackServiceHttp(catalog, fetchImpl);
const github = new GhCliIssues(runner);
const praeforma = new PraeformaSpecClient(http, config.praeformaWebUrl);
const codes = config.projects.map((p) => p.code);
const registry = new ConnectionRegistry();
const melpomene = new HubMelpomeneService({ github, discord, audit: store, allowedRepos: config.melpomeneRepos });
const specs = new HubSpecDraftService({ store, praeforma, github, audit: store, clock, specRepos: config.specRepos, log: () => {} });
const handlers = createMethodHandlers({
  discord: new HubDiscordService(discord),
  sprint: new HubSprintService({ actio: new ActioSprintClient(transport, (p) => world.bindings[p] ?? null, codes, config.actioWebUrl), projects: codes, actioUserOf: (id) => config.actioUsers[id] ?? null, audit: store }),
  calliope: new HubCalliopeService({ store, materials: { collect: async () => [] }, writer: { write: async () => null }, clock, projects: codes, broadcast: () => {} }),
  spec: specs, melpomene, breviarium: new BreviariumClient(http), notion: new NotionBoardClient(config.notionBoards, world.env, fetchImpl), guildId: GLAB,
  notionBoards: config.notionBoards.map(({ id, name }) => ({ id, name })), breviariumProjects: config.projects.map((p) => p.breviariumProject),
});
const authenticator = new HubAuthenticator({ store, discord, clock });
const guards = Object.fromEntries(["block", "monitor"].map((policy) => [policy, new GeoGuard({ allowedCountries: ["JP"], policy, audit: store, notifier: discord, clock })]));
const endpoint = new MelpomeneHttpEndpoint({ authenticator, geo: guards.block, registry, melpomene, audit: store, clock });
let randoms = 0;
const desk = new GlabUnityTokenService({ store, audit: store, clock, glabGuildId: GLAB, random: (size) => new Uint8Array(size).fill(++randoms) });

const sessions = {};
const steps = [];
const done = async (step, result) => {
  await store.flushAudit();
  steps.push({ ...step, asked, ...result });
};
const begin = (step) => {
  now += step.after ?? 1000;
  upstream = step.upstream ?? {};
  discordDown = step.discord_down === true;
  asked = [];
};
const run = async (step) => {
  begin(step);
  if (step.op === "token") {
    const actor = { discordUserId: world.users[step.who], guildId: step.guild === undefined ? GLAB : step.guild };
    const reply = step.sub === "issue" ? issueReply(await desk.issue(actor, step.arg ?? null)) : step.sub === "list" ? listReply(await desk.list(actor)) : revokeReply(await desk.revoke(actor, step.arg));
    return done(step, { reply });
  }
  if (step.op === "leave") {
    delete members[world.users[step.who]];
    registry.closeUser(world.users[step.who]);
    return done(step, { state: view() });
  }
  if (step.op === "job") return done(step, { value: step.enqueue ? await store.enqueueJob(step.enqueue, clock.now().toISOString()) : await specs.processNext() });
  if (step.op === "report") {
    const reply = await endpoint.handle({ origin: step.origin ?? LOCAL, authorization: step.authorization, bodyText: step.posted });
    return done(step, { status: reply.status, body: reply.body });
  }
  if (step.op === "calliope") { await store.save(step.product); return done(step, {}); }
  if (step.op === "ended") {
    const since = new Date(now - step.back).toISOString();
    registry.closeTokens(await store.revokedSince(since), "token revoked");
    registry.closeTokens(await store.expiredBetween(since, clock.now().toISOString()), "token expired");
    return done(step, { state: view() });
  }
  if (step.op === "message") {
    await registry.deliverDiscordMessage(step.channel, world.messages[0], (user, id) => handlersDiscord.canStillRead(user, id));
    return done(step, { state: view() });
  }
  if (step.op === "open") {
    const entry = { sent: [], closed: null, timer: null };
    sessions[step.name] = entry;
    entry.session = new HubSession({
      socket: { send: (text) => entry.sent.push(JSON.parse(text)), close: (code, reason) => { entry.closed = { code, reason }; } },
      origin: step.origin ?? LOCAL, authorization: step.authorization, authenticator, geo: guards[step.policy ?? "block"], registry, handlers, audit: store, clock,
      setTimer: (fn) => { entry.timer = fn; return { cancel: () => { entry.timer = null; } }; },
    });
    await entry.session.start();
    return done(step, { state: view() });
  }
  const entry = sessions[step.name];
  if (step.op === "timeout") entry.timer?.();
  if (step.op === "gone") entry.session.closed();
  if (step.op === "frame") await entry.session.receive(step.text ?? JSON.stringify(step.frame), step.binary === true);
  return done(step, { state: view() });
};
const handlersDiscord = new HubDiscordService(discord);
const LOCAL = { cfCountry: "JP", cfConnectingIp: "203.0.113.9", remoteAddress: "127.0.0.1" };
//今の段で送った物と、この段で閉じた番号だけを見せる
const view = () => {
  const shown = {};
  for (const [name, s] of Object.entries(sessions)) {
    if (s.sent.length > 0 || s.closed) shown[name] = { sent: s.sent.splice(0), closed: s.closed };
    s.closed = null;
  }
  return shown;
};

const plain = (n) => `glu_${Buffer.from(new Uint8Array(32).fill(n)).toString("base64url")}`;
const token = (who, sub, arg, more) => run({ op: "token", who, sub, ...(arg === undefined ? {} : { arg }), ...more });
await token("alice", "issue", null, { guild: null });
await token("alice", "list", undefined, { guild: "9" });
await token("alice", "revoke", "glu_AQEB", { guild: null });
await token("alice", "list");
await token("alice", "issue", " 自宅PC ");
await token("alice", "issue");
await token("alice", "issue", "三つめ");
await token("alice", "issue", "四つめ");
await token("bob", "issue", "b");
await token("bob", "revoke", "glu_AQEBAQEB");
await token("alice", "revoke", "glu_");
await token("alice", "revoke", "あああ");
await token("alice", "revoke", "glu_ZZZZZZ");
await token("alice", "revoke", plain(3));
await token("alice", "list");

const bearer = (n) => `Bearer ${plain(n)}`;
const open = (name, authorization, more) => run({ op: "open", name, ...(authorization ? { authorization } : {}), ...more });
const frame = (name, value, more) => run({ op: "frame", name, frame: value, ...more });
await open("remote", bearer(1), { origin: { cfCountry: null, cfConnectingIp: null, remoteAddress: "192.0.2.5" } });
await open("unknown", `Bearer glu_${T43}`);
await open("malformed", "Bearer x");
await open("revoked", bearer(3));
await open("late");
await run({ op: "timeout", name: "late" });
await open("early");
await frame("early", { v: 1, id: "r", type: "hub.whoami" });
await open("broken");
await run({ op: "frame", name: "broken", text: "{" });
await open("bare");
await frame("bare", { v: 1, type: "auth", payload: { token: plain(1) } });
await frame("bare", { v: 1, id: "x", type: "auth", payload: { token: plain(1) } });
await run({ op: "gone", name: "bare" });
await open("abroad", bearer(1), { origin: { cfCountry: "US", cfConnectingIp: "203.0.113.9", remoteAddress: "127.0.0.1" } });
await open("abroad2", bearer(1), { origin: { cfCountry: "US", cfConnectingIp: "203.0.113.9", remoteAddress: "127.0.0.1" } });
await open("watched", bearer(4), { policy: "monitor", discord_down: false, origin: { cfCountry: "FR", cfConnectingIp: null, remoteAddress: "127.0.0.1" } });
await run({ op: "gone", name: "watched" });
await open("a");
await frame("a", { v: 1, id: "auth-1", type: "auth", payload: { token: plain(1) } });
await open("b", bearer(4));
await open("a2", bearer(1));
await open("a3");
await frame("a3", { v: 1, id: "auth-3", type: "auth", payload: { token: plain(1) } });
await run({ op: "gone", name: "a2" });
await run({ op: "frame", name: "a", text: "{}" });
await run({ op: "frame", name: "a", text: "x", binary: true });
await run({ op: "frame", name: "a", text: "{\"v\":1" });

//1 分 60 件を超えないよう、間を空けて進める
let id = 0;
const call = (type, payload, more = {}) => frame(more.as ?? "a", { v: 1, id: `r${++id}`, type, payload }, { after: 7000, ...(({ as: _as, ...rest }) => rest)(more) });
await call("hub.whoami", {});
await call("no.such", {});
await call("discord.channels.list", {});
await call("discord.channels.list", {}, { discord_down: true });
await call("discord.messages.list", { channelId: OPEN });
await call("discord.messages.list", { channelId: OPEN, before: C, limit: 5 });
await call("discord.messages.list", { channelId: HIDDEN });
await call("discord.messages.list", { channelId: "599999999999999999" });
await call("discord.messages.post", { channelId: OPEN, content: " こんにちは " });
await call("discord.messages.post", { channelId: OPEN, content: "返信", replyTo: "600000000000000001" });
await call("discord.messages.post", { channelId: READONLY, content: "x" });
await call("discord.reactions.add", { channelId: OPEN, messageId: "600000000000000001", emoji: "👍" });
await call("discord.reactions.add", { channelId: READONLY, messageId: "600000000000000001", emoji: "👍" });
await call("discord.subscribe", { channelId: OPEN });
await call("discord.subscribe", { channelId: OPEN }, { as: "b" });
await call("discord.subscribe", { channelId: HIDDEN });
await run({ op: "message", channel: OPEN });
await call("discord.unsubscribe", { channelId: OPEN });
await run({ op: "message", channel: OPEN });
await run({ op: "message", channel: OPEN, discord_down: true });

await call("breviarium.snapshot", {}, { upstream: { "GET http://127.0.0.1:7001/api/projects": { body: [{ code: "cc" }] } } });
await call("breviarium.snapshot", { project: "cc" }, { upstream: { "GET http://127.0.0.1:7001/api/projects/cc/overview": { body: { a: 1.5 } } } });
await call("breviarium.snapshot", { project: "CookieClicker" });
await call("breviarium.snapshot", {});
await call("breviarium.snapshot", {}, { upstream: { "GET http://127.0.0.1:7001/api/projects": { status: 404 } } });
await call("breviarium.snapshot", {}, { upstream: { "GET http://127.0.0.1:7001/api/projects": { status: 500 } } });
await call("breviarium.snapshot", {}, { upstream: { "GET http://127.0.0.1:7001/api/projects": { body: "{" } } });

const Q = "POST https://api.notion.com/v1/data_sources/AAAA-bbbb/query";
const page = { id: "p-1", url: "https://notion.so/p1", properties: { Name: { title: [{ plain_text: "あ" }, { plain_text: "い" }, 3] }, Status: { status: { name: "進行中" } }, Who: { people: [{ name: "neco" }, { name: "" }, { id: 1 }] }, Due: { date: { start: "2026-12-31" } } } };
await call("notion.board.query", { boardId: "tasks" }, { upstream: { [Q]: { body: { results: [page, { id: 5 }, { id: "p-2", properties: { Status: { status: null }, Due: { date: null } } }, null], next_cursor: "n" } } } });
await call("notion.board.query", { boardId: "tasks", cursor: "n" }, { upstream: { [Q]: { body: { next_cursor: null } } } });
await call("notion.board.query", { boardId: "none" });
await call("notion.board.query", { boardId: "plain" });
for (const status of [400, 404, 429, 500]) await call("notion.board.query", { boardId: "tasks" }, { upstream: { [Q]: { status } } });
await call("notion.board.query", { boardId: "tasks" });
const P = "https://api.notion.com/v1/pages/p%2F1";
const mine = { body: { parent: { data_source_id: "aaaabbbb" } } };
await call("notion.board.update", { boardId: "tasks", pageId: "p/1" });
await call("notion.board.update", { boardId: "tasks", pageId: "p/1", title: "新", status: "完了", due: "2026-12-30" }, { upstream: { [`GET ${P}`]: mine, [`PATCH ${P}`]: {} } });
await call("notion.board.update", { boardId: "tasks", pageId: "p/1", due: null }, { upstream: { [`GET ${P}`]: mine, [`PATCH ${P}`]: {} } });
await call("notion.board.update", { boardId: "tasks", pageId: "p/1", title: "x" }, { upstream: { [`GET ${P}`]: { body: { parent: { data_source_id: "other" } } } } });
await call("notion.board.create", { boardId: "tasks", title: "作る", status: "未着手" }, { upstream: { "POST https://api.notion.com/v1/pages": { body: { id: "new" } } } });
await call("notion.board.create", { boardId: "tasks", title: "作る" }, { upstream: { "POST https://api.notion.com/v1/pages": { body: {} } } });

const S = "actio ap-1 GET /api/projects/cc/CookieClicker/sprints";
const TASKS = "actio ap-1 GET /api/tasks?scope=all&project=ap-1&sprint_id=s1&team_id=team-1&limit=500";
const sprint = (more = {}) => ({ id: "s1", name: "冬", goal: "g", startsOn: "2026-12-20", endsOn: "2026-12-27", tasks: { total: 10, byStatus: { done: 5, cancelled: 2 }, project: { total: 4, byStatus: { done: 1 } } }, ...more });
const teams = (...list) => ({ generatedAt: "2026-12-23T18:00:00.000Z", teams: list.map((activeSprint, i) => ({ teamId: `t${i}`, teamName: "n", activeSprint })) });
const rows = { tasks: [{ id: "2", title: "b", status: "open" }, { id: "1", title: "a", status: "open", assigneeId: "actio-alice", deadline: "2026-12-25" }, { id: "3/x", title: "c", status: "in_progress", assigneeId: null }, { id: "4", title: "d", status: "odd" }, { id: "5", title: "e", status: "done" }], nextCursor: null };
const current = (body, more) => call("sprint.current", { project: "CookieClicker" }, { upstream: { [S]: body, [TASKS]: rows }, ...more });
await current(teams(null, sprint()));
await current(teams(sprint({ tasks: { total: 10, byStatus: { done: 5, cancelled: 2 }, project: { total: 1, byStatus: { cancelled: 1 } } } })));
await current(teams(sprint({ tasks: { total: "x", byStatus: { done: "x" } }, goal: 3, name: 4, startsOn: "2026-12-24T00:00:00Z" })));
await current(teams(sprint({ endsOn: "2026-12-24" })));
await current(teams(sprint({ startsOn: "2027-01-01", endsOn: "2027-01-02" })));
await current(teams(sprint({ startsOn: "bad" })));
await current(teams(null));
await current({ generatedAt: "2026-12-23T18:00:00.000Z", teams: [3] });
await current({});
await call("sprint.current", { project: "CookieClicker" }, { upstream: { [S]: teams(sprint()), [TASKS]: { tasks: [{ id: "" }] } } });
await call("sprint.current", { project: "CookieClicker" });
await call("sprint.current", { project: "Unbound" });
await call("sprint.current", { project: "Nope" });
const one = (binding, task) => ({ [`actio ${binding} GET /api/tasks/t%2F1`]: { task } });
const update = (more) => call("sprint.tasks.update", { taskId: "t/1", status: "done" }, more);
await update({ upstream: { ...one("ap-1", { id: "t/1", title: "x", status: "open", assigneeId: "actio-alice", projectId: "ap-1" }), "actio ap-1 PATCH /api/tasks/t%2F1": {} } });
await update({ upstream: { ...one("ap-1", { id: "t/1", title: "x", status: "open", assigneeId: "actio-alice", projectId: "ap-2" }), ...one("ap-2", { id: "t/1", title: "x", status: "open", assigneeId: "actio-alice" }), "actio ap-2 PATCH /api/tasks/t%2F1": {} } });
await update({ upstream: one("ap-1", { id: "t/1", title: "x", status: "open", assigneeId: "other" }) });
await update({ upstream: one("ap-1", { id: "t/1", title: "x", status: "open" }), as: "b" });
await update({});
await update({ upstream: one("ap-1", { id: "t/1", title: "x", status: "open", assigneeId: "actio-alice" }) });

const ghCreate = "gh issue create --repo LUDIARS/CookieClicker --title 落ちる --body-file <file>";
await call("melpomene.report", { title: "落ちる", body: "手順", repo: "LUDIARS/CookieClicker" }, { upstream: { [ghCreate]: "\nhttps://github.com/LUDIARS/CookieClicker/issues/3\n" } });
await call("melpomene.report", { title: "落ちる", body: "手順", repo: "LUDIARS/CookieClicker", labels: ["bug", "a,b"] }, { upstream: { [ghCreate]: "Creating https://github.com/x/1 done" } });
await call("melpomene.report", { title: "落ちる", body: "手順", repo: "LUDIARS/CookieClicker" }, { upstream: { [ghCreate]: "ok xhttps://github.com/1" } });
await call("melpomene.report", { title: "落ちる", body: "手順", repo: "LUDIARS/CookieClicker" });
await call("melpomene.report", { title: "落ちる", body: "手順", repo: "LUDIARS/Other" });

const post = (authorization, body, more) => run({ op: "report", ...(authorization ? { authorization } : {}), posted: typeof body === "string" ? body : JSON.stringify(body), after: 61000, ...more });
await post(undefined, "{}");
await post("Bearer x", "{}");
await post(bearer(3), "{}");
await post(bearer(1), "{", {});
await post(bearer(1), { title: "x" });
await post(bearer(1), "{}", { origin: { cfCountry: null, cfConnectingIp: null, remoteAddress: "192.0.2.5" } });
await post(bearer(1), "{}", { origin: { cfCountry: "US", cfConnectingIp: "203.0.113.9", remoteAddress: "127.0.0.1" } });
await post(bearer(1), { title: "落ちる", body: "手順", repo: "ludiars/cookieclicker", logs: [{ name: "player.log", contentBase64: "44GC" }, { name: "b.txt", contentBase64: "YQ==" }] },
  { upstream: { "gh issue create --repo ludiars/cookieclicker --title 落ちる --body-file <file>": "https://github.com/LUDIARS/CookieClicker/issues/4" } });

await run({ op: "calliope", product: { project: "CookieClicker", summary: "s", draft: true, generatedAt: "2026-12-20T00:00:00.000Z" } });
await call("calliope.product", { project: "CookieClicker" });
await call("calliope.product", { project: "Nope" });

const FR = "http://127.0.0.1:7002/api/projects/pf-1/spec-fragments";
const RE = "http://127.0.0.1:7002/api/projects/pf-1/spec-versions/reconstructions";
const event = { repo: "LUDIARS/CookieClicker", number: 7, headSha: "abcdef0123456789", title: "直す", url: "https://github.com/LUDIARS/CookieClicker/pull/7", draft: false };
const enqueue = (more) => run({ op: "job", enqueue: { ...event, ...more } });
const work = (more) => run({ op: "job", ...more });
const diff = (n) => ({ [`gh pr diff ${n} --repo LUDIARS/CookieClicker`]: "+a\n", [`gh pr comment ${n} --repo LUDIARS/CookieClicker --body-file <file>`]: "" });
const fragment = (n, sha, fid) => ({ [`POST ${FR}`]: { body: { fragment: { id: fid, sourceEventId: `glab-pr:ludiars/cookieclicker#${n}@${sha}` } } } });
await work({});
await enqueue({});
await enqueue({});
await work({ upstream: { ...diff(7), ...fragment(7, "abcdef012345", "f1"), [`POST ${RE}`]: { body: { proposal: { id: "r1", plan: { changes: [1, 2] } } } } } });
await enqueue({ number: 8 });
await work({ upstream: { ...diff(8), ...fragment(8, "abcdef012345", "f2"), [`POST ${RE}`]: { status: 409 } } });
await enqueue({ number: 9 });
await work({ upstream: { ...diff(9), ...fragment(9, "zzz", "f3") } });
await enqueue({ repo: "LUDIARS/Gone" });
await work({});
await call("spec.list", { project: "CookieClicker" });
await call("spec.list", { project: "CookieClicker" }, { upstream: { [`GET ${FR}?limit=100&offset=0`]: { body: { items: [{ id: "f2", disposition: { state: "integrated" } }, { id: "f1", disposition: { state: "pending" } }, 3] } } } });
const first = raw.prepare("SELECT id FROM glab_unity_spec_drafts WHERE pr_number = 7").get().id;
const second = raw.prepare("SELECT id FROM glab_unity_spec_drafts WHERE pr_number = 8").get().id;
await call("spec.get", { id: first });
await call("spec.get", { id: "none" });
await call("spec.review", { id: second, decision: "accept" });
await call("spec.review", { id: "none", decision: "accept" });
await call("spec.review", { id: first, decision: "accept" }, { upstream: { [`GET ${RE}`]: { body: { proposal: { id: "other" } } } } });
await call("spec.review", { id: first, decision: "accept" }, { upstream: { [`GET ${RE}`]: { body: {} } } });
await call("spec.review", { id: first, decision: "reject", comment: " 違う " }, { upstream: { [`GET ${RE}`]: { body: { items: [{ id: "r1", plan: { changes: [1, 2] } }] } }, [`POST ${RE}/r1/decide`]: {} } });
await call("spec.review", { id: first, decision: "accept" });

//数の決まり
for (let i = 0; i < 61; i += 1) await frame("b", { v: 1, id: `n${i}`, type: "hub.whoami" }, { after: i === 0 ? 61000 : 0 });
for (let i = 0; i < 11; i += 1) await frame("a", { v: 1, id: `p${i}`, type: "discord.messages.post", payload: { channelId: OPEN, content: "x" } }, { after: i === 0 ? 61000 : 0 });
await run({ op: "report", authorization: bearer(1), posted: "{}", after: 0 });

await token("alice", "revoke", plain(1));
await frame("a", { v: 1, id: "last", type: "hub.whoami" });
await open("again", bearer(2));
await token("alice", "revoke", plain(2));
await run({ op: "ended", back: 5000 });
await run({ op: "leave", who: "bob" });
await open("left", bearer(4));
await token("alice", "list");
await token("bob", "issue", "期限");
await run({ op: "ended", back: 1000, after: 31 * 24 * 3600 * 1000 });
await open("expired", bearer(4));
await token("bob", "list");
out.steps = steps;

const dump = () => Object.fromEntries(TABLES.map((name) => [name, raw.prepare(`SELECT * FROM ${name} ORDER BY ${name === "glab_unity_calliope" ? "project" : name === "glab_unity_spec_drafts" || name === "glab_unity_tokens" ? "id" : "id"}`).all().map((r) => ({ ...r }))]));
out.dump = dump();

//---- 掃除と人単位の削除

const repo = new GlabUnityHubRetentionRepo({ ...db });
out.exported = Object.fromEntries(await Promise.all([ALICE, BOB].map(async (user) => [user, await repo.exportPerson(user)])));
const D = SIDE_STORE_RETENTION_DAYS;
const plan = [["glab-draft-bodies", D.glabDraftBody, "clearDecidedDraftBodies"], ["glab-review-comments", D.glabReviewComment, "clearReviewComments"], ["glab-reviewers", D.glabReviewer, "clearReviewers"], ["glab-drafts", D.glabDraftRow, "deleteDrafts"],
  ["glab-tokens", D.glabToken, "deleteEndedTokens"], ["glab-audit-network", D.glabAuditNetwork, "clearAuditNetwork"], ["glab-audit", D.glabAudit, "deleteAudit"], ["glab-jobs", D.glabJob, "deleteFinishedJobs"]];
out.erased = { user: ALICE, counts: await repo.erasePerson(ALICE), dump: dump() };
out.cleanup = [];
for (const days of [31, 95, 181, 366]) {
  const at = Date.parse("2026-12-24T01:00:00.000Z") + days * 24 * 3600 * 1000;
  for (const [name, keep, method] of plan) out.cleanup.push({ name, days: keep, cutoff: at - keep * 24 * 3600 * 1000, changed: await repo[method](at - keep * 24 * 3600 * 1000, 3) });
}
out.cleaned = dump();

//大きいので、並びの 1 件を 1 行にする
const lines = (value) => (Array.isArray(value) ? `[\n${value.map((item) => JSON.stringify(item)).join(",\n")}\n]` : JSON.stringify(value));
process.stdout.write(`{\n${Object.entries(out).map(([key, value]) => `"${key}": ${lines(value)}`).join(",\n")}\n}\n`);
process.exit(0);
