// P9 の 3 段め、Actio のチャット連携の中継の期待値を TS 版で書き出す (計画の決定 61)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/actio_chat.mjs > native/parity/fixtures/actio_chat.json
// 動かすのは TS 版そのもの: src/api/actio-chat.ts (口)・src/platform/actio-chat-{proxy,policy,scope-cache,config,destination}.ts。Discord と Slack への送信は記録して決めた応答を返す。
import { register } from "node:module";

process.env.CONCORDIA_LOG_FILE = "0";
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });
const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { actioChatRouter } = await load("api/actio-chat.ts");
const { createChatScopeCache } = await load("platform/actio-chat-scope-cache.ts");
const { readActioChatSecret } = await load("platform/actio-chat-config.ts");
const { readChatDestinations } = await load("platform/actio-chat-destination.ts");

const G = "123456789012345678";
const out = { steps: [] };
let now = 1000;
let calls = [];
//外の応答: URL の後ろが合う最初の物
const replies = {
  "/channels/11111": [200, { guild_id: G }], "/channels/22222": [200, { guild_id: "999999" }], "/channels/33333": [404, {}], "/channels/44444": [200, {}],
  "auth.test": [200, { ok: true, team_id: "T1" }],
};
const request = async (url, init) => {
  calls.push({ url, method: init.method ?? "GET", auth: init.headers.authorization, body: init.body ?? null });
  const found = Object.entries(replies).find(([tail]) => String(url).endsWith(tail));
  const [status, body, headers] = found?.[1] ?? [201, { made: true }, { "retry-after": "7" }];
  if (status === 0) throw new Error("network");
  return new Response(JSON.stringify(body), { status, headers });
};
const credentials = (input) => ({ team: { token: "tok", workspaceId: G }, other: { token: "tok", workspaceId: "555555" }, slack: { token: "xoxb" } })[input.teamId] ?? null;
const router = actioChatRouter({ secret: () => "s", credentials, review: async () => ({}), request, scopeCache: createChatScopeCache({ now: () => now }) });
const step = async (body, over = {}) => {
  if (over.at) now = over.at;
  if (over.replies) Object.assign(replies, over.replies);
  calls = [];
  let answer;
  const controller = new AbortController();
  const handler = router.routes.find((r) => r.path === "/request").handler;
  try {
    const text = typeof body === "string" ? body : JSON.stringify(body);
    const response = await handler({ req: { json: async () => JSON.parse(text), raw: { signal: controller.signal } }, json: (value, status = 200) => Response.json(value, { status }) });
    answer = { status: response.status, body: JSON.parse(await response.text()), retry_after: response.headers.get("retry-after") };
  } catch (error) {
    answer = { status: router.errorHandler(error, { json: (value, status) => status }), body: router.errorHandler(error, { json: (value) => value }), retry_after: null };
  }
  out.steps.push({ at: now, replies: structuredClone(replies), body, answer, calls });
};
const discord = (method, path, body, more = {}) => ({ teamId: "team", platform: "discord", workspaceId: G, method, path, ...(body ? { body } : {}), ...more });
for (const body of ["{", "5", {}, discord("PUT", "/users/@me"), discord("GET", "/users/@me", undefined, { more: 1 }), discord("GET", ""), discord("GET", "/users/@me", undefined, { body: [] })]) await step(body);
const paths = ["/users/@me", "/users/@me/guilds", `/guilds/${G}/channels`, `/guilds/${G}/channels?x=%2e`, "/guilds/654321/channels", `/guilds/${G}/threads/active`, "/channels/11111", "/channels/11111/messages", "/channels/11111/messages?limit=5",
  "/channels/11111/messages/22222", "/channels/11111/messages/22222/threads", "/channels/11111/threads/archived/public", "/channels/11111/threads/archived/private", "/channels/11111/messages/", "/channels/1111", "/channels/11111/%2e%2e", "/channels/11111#a", "/channels\\11111",
  "https://attacker.example/", "/channels/22222", "/channels/33333", "/channels/44444"];
for (const method of ["GET", "POST", "PATCH"]) for (const path of paths) await step(discord(method, path));
await step(discord("GET", "/users/@me", undefined, { workspaceId: "12" }));
await step(discord("GET", "/users/@me", undefined, { teamId: "none" }));
await step(discord("GET", "/users/@me", undefined, { teamId: "other" }));
for (const parent_id of ["11111", "22222", null, 5]) await step(discord("POST", `/guilds/${G}/channels`, { name: "新しい", parent_id }));
await step(discord("PATCH", "/channels/11111", { name: "x" }), { at: 1000 + 10 * 60_000 });
await step(discord("GET", "/channels/33333"), { replies: { "/channels/33333": [0, null] } });
const slack = (method, path, body, more = {}) => ({ teamId: "slack", platform: "slack", workspaceId: "T1", method, path, ...(body ? { body } : {}), ...more });
for (const path of ["auth.test", "conversations.info", "conversations.history", "conversations.replies", "conversations.list", "conversations.create", "conversations.setTopic", "conversations.archive", "chat.postMessage", "chat.delete", "/auth.test"]) await step(slack("POST", path, { channel: "C1", n: 1.5 }));
await step(slack("GET", "auth.test"));
await step(slack("POST", "chat.postMessage", { text: "あ" }, { workspaceId: "T2" }));
await step(slack("POST", "chat.postMessage"), { at: 5_000_000, replies: { "auth.test": [500, {}] } });
await step(slack("POST", "chat.postMessage"), { replies: { "auth.test": [200, { ok: false, team_id: "T1" }] } });

const read = (run, env) => { try { return { value: run(env) }; } catch (error) { return { error: error.message }; } };
const row = { teamId: "KD", subsidiaryId: "glab", workspaceId: "123456" };
const injected = (value) => ({ EXCUBITOR_SERVICE_CONFIG_JSON: typeof value === "string" ? value : JSON.stringify(value) });
out.secrets = [{}, injected(" "), injected({}), injected({ actioChatSharedSecret: "fixture" }), { ACTIO_CHAT_SHARED_SECRET: "", ...injected("bad") }, { ACTIO_CHAT_SHARED_SECRET: "o" }, injected({ actioChatSharedSecret: 1 }), injected("[]"), injected("null"), injected("{x")]
  .map((env) => ({ env, ...read(readActioChatSecret, env) }));
out.destinations = [{}, ...[[], [row], [row, row], [{ ...row, workspaceId: "bad" }], null, {}, [{ ...row, credentialSource: "headquarters" }], [{ ...row, credentialSource: "subsidiary" }], [{ ...row, credentialSource: "x" }], [{ ...row, more: 1 }], [{ ...row, teamId: "" }], [5]]
  .flatMap((value) => [{ CONCORDIA_ACTIO_CHAT_DESTINATIONS: JSON.stringify(value) }, injected({ actioChatDestinations: value })]), injected({}), injected("[]"), { CONCORDIA_ACTIO_CHAT_DESTINATIONS: "" }, { CONCORDIA_ACTIO_CHAT_DESTINATIONS: "[]", ...injected("bad") }]
  .map((env) => ({ env, ...read(readChatDestinations, env) }));
process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
