// P9 の 2 段め、子会社への知らせの送り分けとサービスの稼働の口の期待値を TS 版で書き出す (計画の決定 60)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/org_notices.mjs > native/parity/fixtures/org_notices.json
// 動かすのは TS 版そのもの: src/deploy の宛先の決め方・子会社の候補・配送と、src/api/service-status.ts。DB は移行を全部当てた node:sqlite (ts-db.mjs)。
// 外への送信は globalThis.fetch を差し替えて記録する。子会社の Bot のトークンは "enc:<平文>" と書き、C++ のテストは本物の箱で暗号化した値に読み替える。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb } = await import("./ts-db.mjs");
const { SubsidiaryRepo } = await load("db/subsidiary-repo.ts");
const { ProjectCodesRepo } = await load("db/project-codes-repo.ts");
const { makeDiscordConfigRepo } = await load("db/discord-repo.ts");
const { createDeploymentLookup, createDeploymentDelivery } = await load("deploy/service-deployed-runtime.ts");
const { createReleaseNoticeLookup } = await load("deploy/release-published-runtime.ts");
const { deliverDeploymentNotice } = await load("deploy/service-deployed.ts");
const { serviceStatusRouter } = await load("api/service-status.ts");
const { parseMesh } = await load("service-status/client.ts");

const NOW = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => NOW;
const { db, raw } = await openTsDb(load);
const out = {};

// ---- 送り分け ----
const sub = (id, enabled, channel, token) => `('${id}', '${id}', '', '', 'discord', ${enabled}, ${channel ? `'${channel}'` : "NULL"}, ${token ? `'${token}'` : "NULL"}, 1, 1)`;
const policy = (over) => `'${JSON.stringify({ enabled: true, hq: true, subsidiary_scope: "none", subsidiary_ids: [], ...over })}'`;
const code = (name, project, workflow, deploy, release, notify = "[]") =>
  `('${name}', '${project}', '/r/${name}', 'https://github.com/o/${project}', 'me', 1, 1, '${notify}', ${deploy}, ${release}, ${workflow ? `'${workflow}'` : "NULL"})`;
out.seed = [
  `INSERT INTO subsidiaries(id, name, display_name, description, platform, enabled, channel_id, bot_token_enc, created_at, updated_at) VALUES ${[
    sub("s-bot", 1, "100000000000000000", "enc:bot-1"), sub("s-nobot", 1, "200000000000000000", null), sub("s-off", 0, "300000000000000000", "enc:bot-3"), sub("s-bare", 1, null, "enc:bot-4"), sub("s-bad", 1, "500000000000000000", "broken")].join(", ")}`,
  `INSERT INTO subsidiary_deploy_projects(subsidiary_id, project) VALUES ('s-bot', 'Alpha'), ('s-bot', ' alphag '), ('s-nobot', 'ALPHA'), ('s-off', 'Alpha'), ('s-bare', 'Alpha'), ('s-bare', 'Beta'), ('s-bad', 'Alpha')`,
  `INSERT INTO subsidiary_deploy_notify(subsidiary_id, kind, target, enabled) VALUES ('s-bot', 'subsidiary-channel', '', 1), ('s-bot', 'subsidiary-channel', '101000000000000000', 1), ('s-bot', 'discord', 'discord', 1), ('s-bot', 'slack', 'gone', 0),
   ('s-nobot', 'subsidiary-channel', '', 1), ('s-nobot', 'slack', 'slack', 1), ('s-off', 'subsidiary-channel', '', 1), ('s-bare', 'subsidiary-channel', '', 1), ('s-bare', 'subsidiary-channel', '401000000000000000', 1), ('s-bad', 'subsidiary-channel', '', 1)`,
  `INSERT INTO project_codes(code, project, repo_path, repo_origin, added_by, created_at, updated_at, deploy_notify, deploy_notification, release_notification, revisor_workflow) VALUES ${[
    code("Al", "Alpha", "revisor", "NULL", "NULL", '[{"kind":"discord","target":"discord"}]'), code("Ag", "AlphaG", "github", "NULL", policy({ subsidiary_scope: "operating" })),
    code("Be", "Beta", "revisor", policy({ hq: false, subsidiary_scope: "all" }), "NULL"), code("Ga", "Gamma", null, policy({ subsidiary_scope: "selected", subsidiary_ids: ["s-nobot", "s-off", "s-bad"] }), policy({ enabled: false, subsidiary_scope: "all" })),
    code("De", "Delta", "revisor", policy({ subsidiary_scope: "operating" }), policy({ hq: false, subsidiary_scope: "selected", subsidiary_ids: ["s-bot", "s-gone"] }))].join(", ")}`,
];
for (const sql of out.seed) raw.exec(sql);
const projects = new ProjectCodesRepo(db);
await projects.ready;
const subsidiaries = new SubsidiaryRepo(db);
const hq = [{ kind: "cc-channel", target: "" }, { kind: "discord", target: "discord" }];
const deployLookup = createDeploymentLookup({ projects, subsidiaries, excubitor: { findService: async () => null }, hqTargets: () => hq });
const releaseLookup = createReleaseNoticeLookup({ projects, subsidiaries, hqTargets: () => hq.slice(0, 1) });
let sent = [];
globalThis.fetch = async (url, init) => {
  const auth = init.headers.authorization ?? null;
  sent.push({ url: String(url), auth, body: JSON.parse(init.body) });
  return { ok: !String(url).includes("/500000000000000000/"), status: String(url).includes("/500000000000000000/") ? 403 : 200 };
};
const delivery = (hqToken) => createDeploymentDelivery({
  webhookUrl: (name) => (name === "discord" || name === "slack" ? `https://hooks.example/${name}` : null),
  postCcChannel: async (content) => void sent.push({ cc: content }),
  decryptBotToken: (value) => { if (!value.startsWith("enc:")) throw new Error("broken"); return value.slice(4); },
  hqBotToken: () => hqToken,
});
out.notices = [];
for (const hqToken of ["hq", null]) {
  for (const kind of ["deploy", "release"]) {
    for (const row of projects.list()) {
      sent = [];
      const targets = kind === "deploy" ? (await deployLookup.findProject(row.code)).deploy_notify : await releaseLookup.targets(row.repo_origin);
      const result = await deliverDeploymentNotice({ targets, content: "本文 <!channel>", delivery: delivery(hqToken) });
      out.notices.push({ kind, code: row.code, hq_token: hqToken, targets, ...result, sent });
    }
  }
}

// ---- サービスの稼働の口 ----
const node = (name, peer, over = {}) => ({ node: name, peer_id: peer, is_self: peer === null, status: "up", stale: false, scan_completed_at: NOW - 1000, ...over });
const cover = (name, over = {}) => ({ node: name, covered: true, health: "up", checked_at: NOW - 500, stale: false, ...over });
out.mesh = {
  registered_peers: [{ id: "p1", name: "Branch", enabled: true }, { id: "p2", name: "Lab", enabled: true }],
  generated_at: NOW - 100, stale_after_ms: 60000,
  nodes: [node("host-a", null), node("host-b", "p1"), node("host-c", "p2", { status: "down" })],
  coverage: [
    { code: "cc", name: "Concordia", project_code: "Cc", repository: "https://github.com/o/Concordia", nodes: [cover("host-a"), cover("host-b", { health: "down" })] },
    { code: "memoria", name: "Memoria", project_code: null, nodes: [cover("host-b"), cover("host-c")] },
    { code: "a/b c", name: "Odd", project_code: null, nodes: [cover("host-a", { checked_at: null })] },
  ],
};
let down = false;
const config = makeDiscordConfigRepo(db);
await config.ready;
const router = serviceStatusRouter({ config, exists: async (id) => await subsidiaries.find(id) !== null, read: async () => { if (down) throw new Error("down"); return parseMesh(out.mesh); } });
out.steps = [];
const step = async (method, target, body) => {
  const result = await callRoute(router, method, target || "/", body);
  out.steps.push({ method, target, ...(body === undefined ? {} : { body }), down, status: result.status, response: JSON.parse(result.body) });
};
const base = "/subsidiaries/s-bot";
for (const flag of [false, true]) {
  down = flag;
  await step("GET", "");
  await step("GET", `${base}/settings`);
  await step("GET", `${base}/status`);
  await step("GET", `${base}/candidates`);
  await step("GET", `${base}/candidates?selection=explicit`);
  await step("PUT", `${base}/settings`, { sites: ["self"], services: [] });
}
down = false;
// 無い子会社の 404 は app.use で返るので、ここでは出せない (C++ のテストで見る)
await step("GET", `${base}/candidates?site=self&site=peer%3Ap1`);
await step("GET", `${base}/candidates?site=peer%3Azz`);
await step("GET", `${base}/candidates?site=`);
await step("GET", `${base}/candidates?site=${"x".repeat(121)}`);
for (const body of [undefined, {}, { sites: ["self"], services: [], more: 1 }, { sites: "self", services: [] }, { sites: [""], services: [] }, { sites: ["self"], services: ["peer%3Ap1/cc"] }, { sites: ["peer:zz"], services: [] }]) await step("PUT", `${base}/settings`, body);
await step("PUT", `${base}/settings`, { sites: ["self", "peer:p2", "self", "peer:p1"], services: ["self/cc", "peer%3Ap2/memoria", "self/a%2Fb%20c", "self/cc"] });
await step("GET", `${base}/settings`);
await step("GET", `${base}/candidates`);
await step("GET", `${base}/status`);
await step("GET", "/subsidiaries/s-nobot/settings");
out.stored = raw.prepare("SELECT key, value FROM discord_config ORDER BY key").all().map((row) => ({ ...row }));
process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
