// P9 の 4 段め、スプリントの人の判断の期待値を TS 版で書き出す (計画の決定 62)。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/sprints.mjs > native/parity/fixtures/sprints.json
// 動かすのは TS 版そのもの: src/api/{sprint-dialogues,control-cards}.ts の口・src/sprint-dialogues の台帳・src/discord/sprint-dialogues-{delivery,surface,card,input}.ts。
// Discord は下の偽物 (C++ のテストは同じ状態を REST の形で返す)。C++ 版が受けない相談の案内は、書き出すときに C++ 版の文に直す。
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
const { SprintDialoguesRepository } = await load("sprint-dialogues/repository.ts");
const { sprintDialoguesRouter } = await load("api/sprint-dialogues.ts");
const { controlCardsRouter } = await load("api/control-cards.ts");
const { sprintDelivery } = await load("discord/sprint-dialogues-delivery.ts");
const { sprintDialogueInput } = await load("discord/sprint-dialogues-input.ts");

const G = "100000000000000001", BOT = "100000000000000060", U = "100000000000000050";
let now = Date.parse("2026-12-24T00:00:00.000Z");
Date.now = () => now;
const { db } = await openTsDb(load);
const repo = new SprintDialoguesRepository(db);
const router = sprintDialoguesRouter(repo, () => true);
const cards = controlCardsRouter({ service: {}, sprints: () => repo.list() });

class ApiError extends Error { constructor(status) { super(`discord ${status}`); this.name = "DiscordAPIError"; this.status = status; } }
class Coll extends Map {
  find(fn) { for (const v of this.values()) if (fn(v)) return v; return undefined; }
  last() { return [...this.values()].at(-1); }
}
const state = { channels: [{ id: "100000000000000070", type: 15, name: "other", topic: null }], threads: [] };
let nextId = 200000000000000000n;
const newId = () => String(++nextId);
let fail = {};
//1 回だけ落とす。lost は Discord が受けた後に応答を失う
const hit = (op) => { const f = fail[op]; if (!f) return null; delete fail[op]; return f; };
const before = (op) => { const f = hit(op); if (f && f !== "lost") throw new ApiError(f); if (f === "lost") return () => { throw new Error("response lost"); }; return () => {}; };
const plain = (value) => JSON.parse(JSON.stringify(value));
const messageView = (thread, m) => ({ id: m.id, author: { id: m.author }, webhookId: m.webhook ?? null, content: m.content,
  edit: async (card) => { const after = before("edit"); Object.assign(m, { content: card.content, components: plain(card.components) }); after(); } });
const threadView = (t) => ({
  id: t.id, name: t.name, parentId: t.parent, archived: t.archived, archiveTimestamp: Date.parse(t.archived_at ?? "2026-12-01T00:00:00.000Z"), isThread: () => true, client: { user: { id: BOT } },
  setArchived: async (on) => { t.archived = on; },
  fetchStarterMessage: async () => { const m = t.messages.find((x) => x.id === t.id); return m ? messageView(t, m) : null; },
  messages: { fetch: async (arg) => {
    if (typeof arg === "string") { const m = t.messages.find((x) => x.id === arg); if (!m) throw new ApiError(404); return messageView(t, m); }
    let rows = [...t.messages].reverse();
    if (arg.before) rows = rows.slice(rows.findIndex((m) => m.id === arg.before) + 1);
    return new Coll(rows.slice(0, arg.limit).map((m) => [m.id, messageView(t, m)]));
  } },
  send: async (payload) => {
    const after = before("send");
    t.messages.push({ id: newId(), author: BOT, content: payload.content, nonce: payload.nonce, file: payload.files ? payload.files[0].attachment.toString("utf8") : null });
    after();
  },
});
const forumView = (c) => ({ id: c.id, type: c.type, topic: c.topic, guild, client: { user: { id: BOT } }, threads: {
  fetchActive: async () => ({ threads: new Coll(state.threads.filter((t) => t.parent === c.id && !t.archived).map((t) => [t.id, threadView(t)])) }),
  fetchArchived: async ({ before: at }) => {
    const rows = state.threads.filter((t) => t.parent === c.id && t.archived && (!at || Date.parse(t.archived_at) < at.getTime())).sort((a, b) => (a.archived_at < b.archived_at ? 1 : -1));
    return { threads: new Coll(rows.slice(0, 2).map((t) => [t.id, threadView(t)])), hasMore: rows.length > 2 };
  },
  create: async ({ name, message }) => {
    const after = before("thread");
    const id = newId();
    state.threads.push({ id, name, parent: c.id, archived: false, messages: [{ id, author: BOT, content: message.content, components: plain(message.components) }] });
    after();
    return threadView(state.threads.at(-1));
  },
} });
const guild = { id: G, client: { user: { id: BOT } }, channels: {
  fetch: async (id) => {
    if (id === undefined) { before("channels")(); return new Coll(state.channels.map((c) => [c.id, forumView(c)])); }
    const t = state.threads.find((x) => x.id === id);
    if (!t) throw new ApiError(404);
    return threadView(t);
  },
  create: async ({ type, name, parent, topic }) => {
    const after = before("forum");
    state.channels.push({ id: newId(), type, name, topic, parent_id: parent });
    after();
    return forumView(state.channels.at(-1));
  },
} };
const deliver = sprintDelivery({ guild, parentId: "100000000000000090", repo, origin: async () => "https://actio.example", stopped: () => false, log: { warn: (m) => console.warn(m) } });
const input = sprintDialogueInput({ repo, guildId: G, botId: BOT, allowed: (id) => id === U, stopped: () => false });

const tickets = [];
const reword = (text) => text.replaceAll("相談はこのスレッドへ。決定は", "決定は").replaceAll("履歴と相談はこのスレッドに", "履歴はこのスレッドに")
  .replaceAll("現在の確認カードから判断するか、このスレッドで相談してください。", "現在の確認カードから判断してください。").replace(/DiscordAPIError: discord \d+|Error: response lost/g, "Discord")
  .replace(/[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[0-9a-f]{4}-[0-9a-f]{12}/g, (id) => { if (!tickets.includes(id)) tickets.push(id); return `{ticket${tickets.indexOf(id) + 1}}`; });
const normal = (value) => JSON.parse(reword(JSON.stringify(value)));
const out = { start: plain(state), steps: [] };
const http = async (method, target, body) => {
  let answer;
  const control = target.startsWith("/v1/control");
  try {
    answer = await callRoute(control ? cards : router, method, target.replace(/^\/v1\/(control|sprint-dialogues)/, ""), body);
  } catch (error) {
    answer = router.errorHandler(error, { json: (value, status) => ({ status, body: JSON.stringify(value) }) });
  }
  out.steps.push({ at: now, http: method, target, body: body ?? null, status: answer.status, answer: normal(JSON.parse(answer.body)) });
};
const tick = async (failing = {}, change = null) => {
  if (change) change();
  fail = { ...failing };
  const seeded = change ? plain(state) : null;
  const next = String(nextId + 1n);
  await deliver();
  out.steps.push({ at: now, tick: true, next, ...(seeded ? { seeded: normal(seeded) } : {}), fail: failing, state: normal(state), dialogues: normal((await repo.list()).map((d) => ({ status: d.deliveryStatus, error: d.lastError, delivered: d.deliveredRevision }))) });
  fail = {};
};
const interact = async (kind, custom, over = {}) => {
  const real = custom.replace(/\{ticket(\d+)\}/, (_, n) => tickets[n - 1]);
  const at = { user: U, guild: G, channel: state.threads[0]?.id, message: state.threads[0]?.id, id: newId(), fields: {}, ...over };
  let answer = null;
  const reply = async (r) => { answer = { message: r.content ?? r }; };
  await input.interaction({
    isButton: () => kind === "press", isModalSubmit: () => kind === "modal", guildId: at.guild, channelId: at.channel, id: at.id, user: { id: at.user, bot: false }, customId: real,
    message: { id: at.message, author: { id: BOT }, webhookId: null }, reply, editReply: reply, deferReply: async () => {}, showModal: async (m) => { answer = { modal: m.toJSON() }; },
    fields: { getTextInputValue: (name) => at.fields[name] ?? "", fields: new Map(Object.entries(at.fields)) },
  });
  out.steps.push({ at: now, [kind]: custom, ...at, answer: normal(answer) });
};

const projection = (over = {}) => ({ version: 1, dialogueKey: "actio:t:s", teamId: "t", sprintId: "s", sprintName: "スプリント 1", phase: "planning", revision: 1, sourceFingerprint: "a".repeat(64), held: false, closed: false,
  reason: "計画です", summary: "要約", taskIds: ["b", "a", "b"], actioPath: "/tasks/planning/x y?z=あ", ...over });
const K = "/v1/sprint-dialogues/actio%3At%3As";
await http("GET", "/v1/control/sprints");
await http("GET", K);
for (const body of [undefined, {}, projection({ version: 2 }), projection({ more: 1 }), projection({ teamId: "u" }), projection({ sourceFingerprint: "A".repeat(64) }), projection({ actioPath: "/tasks/planningx" }), projection({ actioPath: "/tasks/planning\\x" }), projection({ revision: 0 }), projection({ revision: 1.5 }), projection({ sprintName: " " }), projection({ phase: "done" })]) await http("PUT", K, body);
await http("PUT", "/v1/sprint-dialogues/actio%3At%3Ax", projection());
await http("PUT", K, projection());
await http("PUT", K, projection({ taskIds: ["a", "b"] }));
await http("PUT", K, projection({ reason: "違う" }));
await http("GET", "/v1/control/sprints");
//フォーラムの作成を断られ、1 分後にやり直す。続けてスレッドの作成の応答を失い、次に見つける
await tick({ forum: 403 });
await tick();
now += 60001;
await tick({ thread: "lost" });
now += 60001;
await tick();
await tick();
await http("GET", K);
const D = out.steps.at(-2).state.threads[0].messages[0].content.match(/sprint-dialogue:([0-9a-f]+)/)[1];
//ボタン
await interact("press", `sd:${D}:1:hold`, { user: "100000000000000051" });
await interact("press", `sd:${D}:1:hold`, { guild: "100000000000000002" });
await interact("press", `sd:${D}:1:burn`);
await interact("press", `sd:${D}:2:hold`);
await interact("press", `sd:${D}:1:hold`, { message: "5" });
await interact("press", `sd:${D}:1:hold`, { channel: "100000000000000071" });
await interact("press", `sd:${D}:1:hold`);
await interact("modal", "sdm:{ticket1}", { fields: { reason: " " } });
await interact("modal", "sdm:{ticket1}", { fields: { reason: "待つ" }, channel: "100000000000000071" });
await interact("modal", "sdm:{ticket1}", { fields: { reason: " 待つ " }, id: "300000000000000001" });
await interact("modal", "sdm:{ticket1}", { fields: { reason: "待つ" }, id: "300000000000000001" });
await interact("modal", "sdm:{ticket1}", { fields: { reason: "待つ" }, id: "300000000000000002" });
await interact("modal", "sdm:nope", { fields: { reason: "待つ" } });
await http("GET", "/v1/sprint-dialogues/events");
await http("GET", "/v1/sprint-dialogues/events?limit=0");
await http("GET", "/v1/sprint-dialogues/events?limit=x");
const E = `/v1/sprint-dialogues/events/${encodeURIComponent(`discord:${G}:300000000000000001`)}/ack`;
for (const body of [undefined, { outcome: "applied" }, { outcome: "applied", reason: " " }]) await http("POST", E, body);
await http("POST", "/v1/sprint-dialogues/events/none/ack", { outcome: "applied", reason: "ok" });
await http("POST", E, { outcome: "applied", reason: " 反映しました " });
await http("POST", E, { outcome: "applied", reason: "反映しました" });
await http("POST", E, { outcome: "rejected", reason: "反映しました" });
await tick({ send: 403 });
await tick();
now += 60001;
await tick({ send: "lost" });
now += 60001;
await tick();
//版が進む: 保留中・差し戻し・終わり。閉じたスレッドは開け、長い文は添付にする
await http("PUT", K, projection({ revision: 3, phase: "acceptance", held: true, reason: "長".repeat(1000), summary: "x".repeat(1200) }));
await http("PUT", K, projection({ revision: 2 }));
await interact("press", `sd:${D}:3:resume`);
await tick({}, () => { state.threads[0].archived = true; state.threads[0].archived_at = "2026-12-20T00:00:00.000Z"; });
await interact("press", `sd:${D}:3:reject`);
await interact("modal", "sdm:{ticket2}", { fields: { reason: "だめ" } });
await interact("modal", "sdm:{ticket2}", { fields: { reason: "だめ", taskIds: "a, z" } });
await interact("modal", "sdm:{ticket2}", { fields: { reason: "だめ", taskIds: " a,\u3000b a\n" }, id: "300000000000000003" });
await http("GET", "/v1/sprint-dialogues/events?limit=1");
await http("POST", `/v1/sprint-dialogues/events/discord%3A${G}%3A300000000000000003/ack`, { outcome: "rejected", reason: "ア".repeat(2000) });
await tick();
await http("PUT", K, projection({ revision: 4, phase: "implementation" }));
await tick();
await interact("press", `sd:${D}:4:resubmit`);
now += 600001;
await interact("modal", "sdm:{ticket3}", { fields: { reason: "遅い" } });
await http("PUT", K, projection({ revision: 5, phase: "retrospective" }));
await tick({ edit: 500 });
now += 60001;
await tick();
await interact("press", `sd:${D}:5:approve`, { id: "300000000000000004" });
await http("GET", "/v1/sprint-dialogues/events");
await interact("press", `sd:${D}:5:hold`);
await http("PUT", K, projection({ revision: 6, phase: "next_planning", closed: true }));
await interact("modal", "sdm:{ticket4}", { fields: { reason: "終わり" } });
await tick();
//2 つめのスプリント: 閉じた物の頁をめくって前のスレッドを見つける。作った人が違えば使わない
await http("PUT", "/v1/sprint-dialogues/actio%3At%3As2", projection({ dialogueKey: "actio:t:s2", sprintId: "s2", sprintName: "長い名前".repeat(20) }));
const { createHash } = await import("node:crypto");
const D2 = createHash("sha256").update("actio:t:s2").digest("hex").slice(0, 24);
const forumId = state.channels.at(-1).id;
await tick({}, () => {
  for (let i = 0; i < 5; i++) state.threads.push({ id: `40000000000000000${i}`, name: i === 4 ? `前の [${D2}]` : `ほか ${i}`, parent: forumId, archived: true, archived_at: `2026-11-0${9 - i}T00:00:00.000Z`,
    messages: [{ id: `40000000000000000${i}`, author: i === 4 ? U : BOT, content: `x\n\nsprint-dialogue:${D2}` }] });
});
now += 60001;
await tick({}, () => { state.threads.at(-1).messages[0].author = BOT; });
//同じ印のフォーラムが 2 つ
await http("PUT", K, projection({ revision: 7, phase: "next_planning", closed: true, summary: "追記" }));
await tick({}, () => { state.channels.push({ id: "500000000000000001", type: 15, name: "写し", topic: "Concordia sprint dialogues v1" }); });
await http("GET", K);
await http("GET", "/v1/control/sprints");
process.stdout.write(`${JSON.stringify(out, null, 1)}\n`);
