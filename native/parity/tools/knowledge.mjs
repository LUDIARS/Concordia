// ナレッジフローとナレッジ検索 (計画の決定 71、P9-13) の期待値を TS 版で書き出す。
//   ZOD_DIR=<zod の場所> node --experimental-transform-types --no-warnings native/parity/tools/knowledge.mjs > native/parity/fixtures/knowledge.json
// 動かすのは TS 版そのもの: src/knowledge-flow/* の受付・台帳・ワーカー・判断・配達・Memoria・レビュー画面、src/discord と src/slack の受け口、
// src/api/knowledge-channels.ts、src/knowledge-search/* の全部、委託の指示文。
// AI・Web・Actio・Memoria・Discord・Slack は偽物。委託の結果は、保存先のファイルを先に置いて「済んだ段」にする。
import { register, syncBuiltinESMExports } from "node:module";
import crypto from "node:crypto";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

process.env.CONCORDIA_LOG_FILE = "0";
process.env.CONCORDIA_VESTIGIUM = "0";
process.env.NODE_ENV = "test";
for (const level of ["log", "info", "warn", "debug", "error"]) console[level] = (...args) => process.stderr.write(`${args.join(" ")}\n`);
const world = { now: 1_800_000_000, ids: 0 };
crypto.randomUUID = () => `00000000-0000-4000-8000-${String(++world.ids).padStart(12, "0")}`;
syncBuiltinESMExports();
register("./ts-loader.mjs", import.meta.url, { data: { zodDir: process.env.ZOD_DIR } });

const src = new URL("../../../src/", import.meta.url);
const load = (path) => import(new URL(path, src).href);
const { callRoute } = await import("./hono-call.mjs");
const { openTsDb, tableColumns } = await import("./ts-db.mjs");
const { articleSubmission } = await load("knowledge-flow/slack-article.ts");
const { parseWatchTarget, watchedChannels } = await load("knowledge-flow/watched-channels.ts");
const { isNotionSource } = await load("knowledge-flow/notion-article-source.ts");
const analysis = await load("knowledge-flow/article-analysis.ts");
const ledger = await load("knowledge-flow/article-ledger.ts");
const { advanceArticle } = await load("knowledge-flow/article-worker.ts");
const { startThreadDelivery } = await load("knowledge-flow/thread-delivery.ts");
const { publishApprovedArticle } = await load("knowledge-flow/memoria-publication.ts");
const { reviewServer } = await load("knowledge-flow/review-server.ts");
const { createAutoArticleInbox, createRequestedArticleInbox } = await load("knowledge-flow/article-triggers.ts");
const { discordArticleFlow } = await load("discord/knowledge-flow.ts");
const { receiveSlackKnowledgeReaction, isSlackKnowledgeReaction } = await load("slack/knowledge-reaction.ts");
const { knowledgeChannelsRouter } = await load("api/knowledge-channels.ts");
const templates = await load("delegation/knowledge-article-templates.ts");
const okf = await load("knowledge-search/okf.ts");
const command = await load("knowledge-search/command.ts");
const answer = await load("knowledge-search/answer.ts");
const { renderKnowledgeHtml } = await load("knowledge-search/html-report.ts");
const trial = await load("knowledge-search/trial.ts");
const { buildTaggingPrompt } = await load("knowledge-search/tagger.ts");
const { loadCorpus } = await load("knowledge-search/corpus.ts");
const { buildKnowledgeSearchRuntime } = await load("knowledge-search/runtime.ts");
const { knowledgeSearchSlack } = await load("knowledge-search/slack-adapter.ts");

const RealDate = Date;
globalThis.Date = class extends RealDate {
  constructor(...args) { if (args.length) super(...args); else super(world.now * 1000); }
  static now() { return world.now * 1000; }
};
const out = {};
const outcome = (fn) => { try { return { value: fn() ?? null }; } catch (error) { return { error: error.message }; } };

// ---- 記事の URL と監視先 ----
const message = (text, more = {}) => ({ ts: "10.1", user: "U1", text, ...more });
out.submissions = [
  message("これ https://example.org/a?x=1&amp;y=2#frag と <https://example.org/b|題 名> と <http://example.org/c>"), message("HTTPS://EXAMPLE.org/A/../b、続き https://example.org/日本語　空白 <https://example.org/|> <https://bad host/>"),
  message("https://user:pw@example.org/ https:// http://[bad https://example.org/a https://example.org/a#2"), message("<https://example.org/a|b\nc> x<https://example.org/d <https://example.org/e"), message("無い"), message(undefined),
  message("https://example.org/a", { thread_ts: "9.1" }), message("https://example.org/a", { subtype: "thread_broadcast" }), message("https://example.org/a", { subtype: "bot_message" }), message("https://example.org/a", { bot_id: "B" }),
  message("https://example.org/a", { user: "BOT" }), message("https://example.org/a", { user: undefined }), message("https://example.org/a", { ts: undefined }),
  { subtype: "message_changed", message: message("https://example.org/a https://example.org/b"), previous_message: { text: "https://example.org/a#old" } }, { subtype: "message_changed", message: message("https://example.org/a") }, { subtype: "message_changed" },
].map((event) => ({ event, submission: articleSubmission(event, "BOT") }));
const G = "100000000000000001", C1 = "200000000000000001", C2 = "200000000000000002";
out.targets = [`https://discord.com/channels/${G}/${C1}`, ` https://www.discord.com/channels/${G}/${C1}/ `, `https://discord.com/channels/${G}/${C1}/3`, `http://discord.com/channels/${G}/${C1}`, "https://discord.com/channels/1/2", "T0AB/C0AB", "https://app.slack.com/client/T0AB/G1/",
  "T0AB/D1", "t0ab/C1", "T/C1", "T0AB", "", "T0AB/C1/x", "T0AB//C1", "https://app.slack.com/client/T0AB"].map((input) => ({ input, target: parseWatchTarget(input) }));
const N = "3d6e4c0e4c11804da4efd5d67886e6ba";
out.notion = [`https://www.notion.so/team/Title-${N}`, `https://notion.so/${N}?v=1`, "https://a.notion.site/3d6e4c0e-4c11-804d-a4ef-d5d67886e6ba", `https://www.notion.so/x?p=${N}`, "https://www.notion.so/product", `http://www.notion.so/${N}`, `https://www.notion.so:444/${N}`,
  `https://u:p@www.notion.so/${N}`, `https://evilnotion.so/${N}`, `https://notion.site/${N}`, "not a url", `https://x.notion.site/${N.toUpperCase()}`].map((url) => ({ url, notion: isNotionSource(url) }));

// ---- 評価 ----
const article = analysis.toPage("https://example.org/a", "題", "手順は速くなる。待ち時間は 100 ms から 40 ms になった。設定を変える。");
const s1 = analysis.toPage("https://source.example/1", "資料1", "測定では待ち時間が 100 ms から 40 ms に減った。通常の負荷。");
const s2 = analysis.toPage("https://source.example/2", "資料2", "高負荷では 40 ms が -90.5 ms 相当。設定を変えると速い。");
const copy = analysis.toPage("https://source.example/copy", "写し", article.text);
const claim = (articleQuote, sourceUrl, sourceQuote, statement = "主張") => ({ statement, articleQuote, sourceUrl, sourceQuote });
const good = claim("手順は速くなる", s1.url, "40 ms に減った"), step = claim("設定を変える", s2.url, "設定を変えると速い", "設定を変える");
const measure = (more = {}) => ({ url: s1.url, quote: "100 ms から 40 ms", control: 100, intervention: 40, unit: "ms", condition: "通常", lowerBetter: true, metric: "待ち", basis: "平均", scenario: "通常", ...more });
const base = { summary: "要約 \"引用\"", intent: "目的", audience: "開発者", difficulty: "中", conditions: "条件", category: "開発", tags: ["a", "b"], verdict: "採用候補", rationale: "理由", comparison: "比較", counterexamples: "反例", effect: "試算", claims: [good], steps: [step], technical: true, measurements: [measure()] };
const evaluations = [base, { ...base, claims: [] }, { ...base, claims: [good, claim("無い文", s1.url, "40 ms")] }, { ...base, claims: [claim("手順は速くなる", "https://source.example/none", "40 ms")] }, { ...base, claims: [claim("手順は速くなる", copy.url, "手順は速くなる")] }, { ...base, steps: [] },
  { ...base, steps: [], technical: false }, { ...base, steps: [claim("設定を変える", s2.url, "無い")] }, { ...base, measurements: [] }, { ...base, measurements: [], effect: "算定不能" }, { ...base, measurements: [measure({ control: 90 })] }, { ...base, measurements: [measure({ unit: "s" })] },
  { ...base, measurements: [measure(), measure({ scenario: "反例", control: 40, intervention: 100 })] }, { ...base, measurements: [measure(), measure({ scenario: "反例", control: 40, intervention: 100, metric: "別" })] }, { ...base, measurements: [measure({ lowerBetter: false })] },
  { ...base, measurements: [measure({ url: s2.url, quote: "40 ms が -90.5 ms", control: 40, intervention: -90.5 })] }, { ...base, extra: 1 }, { ...base, tags: ["1", "2", "3", "4", "5", "6"] }, { ...base, category: "別" }, { ...base, verdict: "採用" }, { ...base, technical: "true" },
  { ...base, claims: [{ ...good, statement: "" }] }, { ...base, summary: undefined }, { ...base, measurements: [measure({ scenario: "普通" })] }, { ...base, measurements: [measure({ control: "100" })] }, [], null, "x"];
out.evaluation = { article, sources: [s1, s2, copy], cases: evaluations.map((value) => {
  const parsed = analysis.parseSavedEvaluation(JSON.stringify(value) ?? "null");
  if (!parsed) return { value: value ?? null, parsed: null };
  const verified = analysis.verifyEvaluation(parsed, article, [s1, s2, copy]);
  const report = { evaluation: verified, evidence: [s1], unavailable: ["https://gone.example/"] };
  return { value, parsed: analysis.parseSavedEvaluation(JSON.stringify(value)), verified, report: ledger.renderReport(7, "題", report) };
}) };
out.fractions = [0.1225, 0.1275, 0.3333, 0.5, 0.0005, 0.99951, 0.12250000001].map((breakEven) => ({ breakEven, line: ledger.renderReport(1, "t", { evaluation: { ...base, measurements: [], breakEven }, evidence: [], unavailable: [] }).split("\n").find((l) => l.startsWith("平均便益")) }));
const template = (name) => templates.KNOWLEDGE_ARTICLE_TEMPLATES.find((t) => t.call_name === name).prompt_template;
out.prompts = { research: template(templates.GROK_KNOWLEDGE_RESEARCH), evaluation: template(templates.CLAUDE_KNOWLEDGE_EVALUATION), rubric: readFileSync(new URL("../skills/knowledge-article-evaluation/SKILL.md", src), "utf8").replace(/\r\n/g, "\n").replace(/^---\n[\s\S]*?\n---\n\n/, "") };

// ---- 表 ----
const { db, raw: sql } = await openTsDb(load);
sql.function("unixepoch", () => world.now);
const TABLES = ["articles", "receipts", "jobs", "notifications", "decisions", "documents", "thread_materials", "memoria_publications", "publication_channel", "channels", "settings"].map((n) => `knowledge_flow_${n}`);
out.tables = Object.fromEntries([...TABLES, "knowledge_search_requests", "knowledge_search_tags"].map((name) => [name, tableColumns(sql, name)]));

// ---- 受付からレビュー・配達まで ----
const BOT = "300000000000000009", USER = "300000000000000001";
const T_PUBLIC = "200000000000000011", T_PRIVATE = "200000000000000012";
const channels = [{ id: C1, type: 0, parent_id: null }, { id: C2, type: 0, parent_id: null }, { id: T_PUBLIC, type: 11, parent_id: C1 }, { id: T_PRIVATE, type: 12, parent_id: C1 }];
Object.assign(out, { guild: G, bot: BOT, channels });
const flow = { writes: [], fail: null, threads: new Set() };
class ApiError extends Error { constructor(status) { super(`discord ${status}`); this.status = status; } }
const files = (list) => (list ?? []).map((f) => ({ name: f.name, text: f.attachment.toString("utf8") }));
const threadOf = (id, parentId) => ({ id, parentId, guildId: G, type: 11, isThread: () => true, isTextBased: () => true, send: async (options) => {
  if (flow.fail) { const fail = flow.fail; flow.fail = null; throw fail === "network" ? new Error("network") : new ApiError(fail); }
  flow.writes.push({ op: "send", channel: id, content: options.content, allowed_mentions: options.allowedMentions, files: files(options.files) });
} });
const channelOf = (id) => {
  const row = channels.find((c) => c.id === id);
  if (!row) return flow.threads.has(id) ? threadOf(id, C1) : null;
  if (row.type >= 10) return { ...threadOf(id, row.parent_id), type: row.type };
  return { id, type: row.type, parentId: row.parent_id, guildId: G, isThread: () => false, isTextBased: () => true, messages: { fetch: async (messageId) => ({ id: messageId, thread: null, hasThread: flow.threads.has(messageId),
    startThread: async ({ name }) => { flow.threads.add(messageId); flow.writes.push({ op: "thread", channel: id, message: messageId, name }); return threadOf(messageId, id); } }) } };
};
const client = { user: { id: BOT }, channels: { fetch: async (id) => { const found = channelOf(id); if (!found) throw new ApiError(404); return found; } } };
const messageOf = (m) => ({ id: m.id, guildId: G, channelId: m.channel_id, channel: channelOf(m.channel_id), content: m.content, author: { id: m.author.id, bot: Boolean(m.author.bot) }, webhookId: m.webhook_id ?? null, system: ![0, 19, 20, 23].includes(m.type ?? 0),
  editedTimestamp: m.edited_timestamp ? RealDate.parse(m.edited_timestamp) : null, member: { permissions: { has: () => m.manager === true } }, client,
  reply: async (options) => { flow.writes.push({ op: "reply", channel: m.channel_id, message: m.id, content: typeof options === "string" ? options : options.content }); } });
const post = (n, channel, content, more = {}) => ({ id: `4000000000000000${String(n).padStart(2, "0")}`, channel_id: channel, content, author: { id: USER }, type: 0, ...more });

const intervals = [];
globalThis.setInterval = (run, ms) => { intervals.push({ run, ms }); return { unref() {} }; };
globalThis.clearInterval = () => {};
const logs = [];
const articles = await discordArticleFlow(db, client, G, { subsidiary: false, isIntakeUserAllowed: (id) => id === USER, log: (m) => logs.push(m) });
const watches = watchedChannels(db);
const router = knowledgeChannelsRouter(watches, () => true);
const slackAuto = createAutoArticleInbox(db, ["T1/C1"], (team, channel) => watches.has("slack", team, channel), () => watches.autoReceive());
const slackRequested = createRequestedArticleInbox(db);
const root = mkdtempSync(join(tmpdir(), "knowledge-parity-"));

const tasks = new Map();
const calls = [];
const world2 = { down: false };
const reply = (body, status = 200) => ({ ok: status < 300, status, json: async () => body });
globalThis.fetch = async (target, init) => {
  const url = new URL(target), body = init.body ? JSON.parse(init.body) : null;
  if (world2.down) return reply({}, 503);
  if (url.pathname === "/v1/delegation/invoke") return reply({ ok: true, reused: true, terminal: true, run: { id: "r", status: "completed", created_at: 0 } });
  if (url.pathname.startsWith("/v1/knowledge-flow/runs/")) return reply({ ok: true });
  const made = /articles\/(\d+)\/task$/.exec(url.pathname);
  if (made) {
    const reference = `actio:t${made[1]}`;
    calls.push(["ensure", Number(made[1]), body.url, body.source]);
    if (!tasks.has(reference)) tasks.set(reference, "open");
    return reply({ reference, actio_status: tasks.get(reference), repo_path: "repo" });
  }
  if (url.pathname.endsWith("/tasks/status")) {
    const reference = url.searchParams.get("reference");
    calls.push(["status", reference]);
    return reply({ reference, actio_status: tasks.get(reference), repo_path: "repo" });
  }
  calls.push(["set", body.reference, body.status]);
  tasks.set(body.reference, { pending: "open", delegated: "in_progress" }[body.status] ?? body.status);
  return reply({ ok: true });
};

const COLUMNS = { articles: "id,url,state", receipts: "rowid AS seq,*", notifications: "rowid AS seq,*", decisions: "article_id,action,document" };
const last = {};
const snapshot = () => Object.fromEntries(TABLES.flatMap((table) => {
  const rows = sql.prepare(`SELECT ${COLUMNS[table.slice(15)] ?? "*"} FROM ${table} ORDER BY rowid`).all().map((r) => ({ ...r }));
  for (const row of rows) {
    for (const key of ["page", "report"]) if (typeof row[key] === "string") row[key] = JSON.parse(row[key]);
    if ("error" in row) row.error = row.error !== null;
  }
  const text = JSON.stringify(rows);
  if (last[table] === text) return [];
  last[table] = text;
  return [[table, rows]];
}));
const steps = [];
const done = (stepOf) => {
  const writes = flow.writes.splice(0);
  steps.push({ now: world.now, ...stepOf, ...(writes.length ? { writes } : {}), ...(calls.length ? { calls: calls.splice(0) } : {}), tables: snapshot() });
};
const route = async (method, path, body) => { const response = await callRoute(router, method, path, body); done({ do: "route", method, path, body: body ?? null, status: response.status, response: JSON.parse(response.body) }); };
const discord = async (event, data) => {
  const m = messageOf(data);
  const isCommand = event === "MESSAGE_CREATE" && /^ナレッジ監視\s+(登録|解除)(?:\s|$)/.test(m.content ?? "");
  const handled = isCommand || articles.monitored(m) !== null;
  if (isCommand) await articles.command(m);
  else if (handled && event === "MESSAGE_CREATE") await articles.receive(m);
  else if (handled && m.editedTimestamp) await articles.receive(m, { content: null });
  done({ do: "discord", event, data, handled });
};
const react = async (data, user = USER, emoji = { id: null, name: "📚" }) => {
  await articles.react({ emoji, message: { partial: true, guildId: G, fetch: async () => messageOf(data) } }, { id: user, bot: user === BOT });
  done({ do: "react", data, user, emoji });
};
const slack = async (event_id, event) => { await slackAuto("T1", event_id, event, "UBOT"); done({ do: "slack", team: "T1", event_id, event }); };
const slackReact = async (event, messages) => {
  if (isSlackKnowledgeReaction(event)) await receiveSlackKnowledgeReaction({ receive: slackRequested, botUserId: "UBOT", fetchMessages: async () => messages, isIntakeUserAllowed: (id) => id === "U1", log: (m) => logs.push(m) }, "T1", event);
  done({ do: "slack-react", event, messages });
};
const markdown = (title, text) => `# ${title}\n\n## 原文\n\n${text}\n\n## 要約\n\n要約\n`;
// stages: {article: [題, 本文], research: [{notes, sources}...], evaluation}。無い段は委託が結果なしで終わる
const work = async (at, id, generation, stages = {}, more = {}) => {
  world.now = at;
  const dir = join(root, String(id), `g${generation}`);
  mkdirSync(dir, { recursive: true });
  if (stages.article) writeFileSync(join(dir, "article.md"), markdown(...stages.article));
  (stages.research ?? []).forEach((r, i) => writeFileSync(join(dir, `research-${i}.json`), JSON.stringify(r)));
  if (stages.evaluation) writeFileSync(join(dir, "evaluation.json"), JSON.stringify(stages.evaluation));
  world2.down = more.down === true;
  let failed = false;
  try { await advanceArticle(db, { ccUrl: "http://127.0.0.1:1", articleDir: root }); } catch { failed = true; }
  world2.down = false;
  let input = null;
  try { input = JSON.parse(readFileSync(join(dir, "evaluation-input.json"), "utf8")); } catch { /* 評価まで進んでいない */ }
  done({ do: "work", id, stages, down: more.down === true, failed, input });
};
const setTask = (id, status) => { tasks.set(`actio:t${id}`, status); done({ do: "task", reference: `actio:t${id}`, status }); };
const decide = async (id, action) => { const result = await ledger.decide(db, id, action).then(() => null, (error) => error.message); done({ do: "decide", id, action, error: result }); };
const fire = async (stop) => { for (const item of intervals.splice(0)) if (item.ms === 2000) item.run(); await stop(); };
const deliverDiscord = async (at, fail = null) => { world.now = at; flow.fail = fail; await fire(articles.startDelivery((m) => logs.push(m))); flow.fail = null; done({ do: "deliver-discord", fail }); };
const deliverSlack = async (at, error = null) => {
  world.now = at;
  await fire(startThreadDelivery(db, async (channel, thread, text) => {
    if (error) throw error === "network" ? new Error("network") : Object.assign(new Error(error), { data: { error } });
    flow.writes.push({ op: "slack", channel, thread_ts: thread, text });
  }, (m) => logs.push(m)));
  done({ do: "deliver-slack", error });
};
const memoria = async (at, status, body) => {
  world.now = at;
  let failed = false;
  await publishApprovedArticle(db, "http://127.0.0.1:5180", async (url, init) => { flow.writes.push({ op: "memoria", method: init.method, url: String(url), body: JSON.parse(init.body) }); return reply(body, status); }).catch(() => { failed = true; });
  done({ do: "memoria", status, body, failed });
};
const review = async () => {
  const html = await new Promise((resolve) => {
    const res = { setHeader() {}, writeHead() { return this; }, end(body) { resolve(body); } };
    reviewServer(db).emit("request", { headers: { host: "127.0.0.1:8787" }, url: "/", method: "GET" }, res);
  });
  done({ do: "review", main: /<main>([\s\S]*)<\/main>/.exec(html)[1] });
};
const exec = (statement) => { sql.exec(statement); done({ do: "sql", sql: statement }); };
const t0 = world.now;

await route("GET", "/");
await route("PUT", "/auto-receive", { enabled: "yes" });
await route("PUT", "/auto-receive", "{");
await route("POST", "/", { target: "どこ", enabled: true });
await route("POST", "/", { target: "T1/C2" });
await route("POST", "/", { target: "T1/C2", enabled: true });
await discord("MESSAGE_CREATE", post(1, C1, "https://example.org/unwatched"));
await discord("MESSAGE_CREATE", post(2, C1, "ナレッジ監視 登録"));
await discord("MESSAGE_CREATE", post(3, C1, "ナレッジ監視 登録", { manager: true }));
await discord("MESSAGE_CREATE", post(4, C1, `ナレッジ監視　登録 https://discord.com/channels/${G}/${C2} `, { manager: true }));
await discord("MESSAGE_CREATE", post(5, C1, `ナレッジ監視 解除 https://discord.com/channels/${G}/${C2}`, { manager: true }));
await discord("MESSAGE_CREATE", post(6, C1, "ナレッジ監視 登録 T1/C1", { manager: true }));
await discord("MESSAGE_CREATE", post(7, C1, "ナレッジ監視 登録 a b", { manager: true }));
await discord("MESSAGE_CREATE", post(8, C1, "ナレッジ監視 登録済み https://example.org/while-off"));
await discord("MESSAGE_CREATE", post(9, C1, "自動受付が切 https://example.org/while-off"));
await slack("E0", { channel: "C1", ts: "1.0", user: "U1", text: "https://example.org/while-off" });
await route("PUT", "/auto-receive", { enabled: true });
await discord("MESSAGE_CREATE", post(10, C1, "記事 https://example.org/a と https://example.org/b", {}));
await discord("MESSAGE_CREATE", post(10, C1, "記事 https://example.org/a と https://example.org/b", {}));
await discord("MESSAGE_CREATE", post(11, T_PUBLIC, "スレッド https://example.org/a"));
await discord("MESSAGE_CREATE", post(12, T_PRIVATE, "非公開 https://example.org/private"));
await discord("MESSAGE_CREATE", post(13, C1, "bot https://example.org/bot", { author: { id: USER, bot: true } }));
await discord("MESSAGE_CREATE", post(14, C1, "webhook https://example.org/hook", { webhook_id: "9" }));
await discord("MESSAGE_UPDATE", post(10, C1, "記事 https://example.org/a と https://example.org/b と https://example.org/c", { edited_timestamp: "2027-01-15T08:00:01.000Z" }));
await discord("MESSAGE_UPDATE", post(10, C1, "https://example.org/embed", {}));
await react(post(20, C2, "別の所 https://example.org/d"));
await react(post(20, C2, "別の所 https://example.org/d"));
await react(post(21, C2, "権限なし https://example.org/e"), "300000000000000002");
await react(post(21, C2, "違う絵文字 https://example.org/e"), USER, { id: null, name: "👍" });
await react(post(21, C2, "独自の絵文字 https://example.org/e"), USER, { id: "1", name: "📚" });
await react(post(22, T_PRIVATE, "非公開 https://example.org/e"));
await react(post(23, T_PUBLIC, "公開スレッド https://example.org/x-post"));
await react(post(24, C2, "bot https://example.org/e", { author: { id: "5", bot: true } }));
await slack("E1", { channel: "C1", ts: "2.0", user: "U1", text: "<https://example.org/slack|記事>" });
await slack("E1", { channel: "C1", ts: "2.0", user: "U1", text: "<https://example.org/slack|記事>" });
await slack("E2", { channel: "C2", ts: "3.0", user: "U1", text: "https://example.org/slack", thread_ts: "2.5" });
await slack("E3", { channel: "C3", ts: "4.0", user: "U1", text: "https://example.org/else" });
await slack("E4", { channel: "C1", subtype: "message_changed", message: { ts: "2.0", user: "U1", text: "https://example.org/slack https://example.org/slack2" }, previous_message: { text: "https://example.org/slack" } });
const books = (more = {}) => ({ type: "reaction_added", user: "U1", reaction: "books", item: { type: "message", channel: "C9", ts: "7.0" }, ...more });
await slackReact(books(), [{ ts: "6.0", user: "U1", text: "https://example.org/parent" }, { ts: "7.0", thread_ts: "6.0", user: "U2", text: "https://example.org/reacted" }]);
await slackReact(books({ reaction: "books::skin-tone-2" }), [{ ts: "7.0", thread_ts: "6.0", user: "U2", text: "https://example.org/reacted" }]);
await slackReact(books({ user: "U2" }), [{ ts: "7.0", user: "U2", text: "https://example.org/no" }]);
await slackReact(books(), [{ ts: "8.0", user: "U2", text: "https://example.org/no" }]);
await slackReact(books(), [{ ts: "7.0", bot_id: "B", text: "https://example.org/no" }]);
await slackReact(books({ item: { type: "file" } }), []);

exec(`INSERT INTO knowledge_flow_publication_channel(singleton,guild,channel) VALUES (1,'${G}','${C1}')`);
const research = (sources, notes = "メモ") => ({ notes, sources: sources.map((s) => ({ url: s.url, title: s.title, text: s.text })) });
const full = { article: ["速い手順", article.text], research: [research([s1, { url: article.url, title: "同じ", text: "同じ記事" }], "支持"), research([s2, s1], "反例")], evaluation: base };
await work(t0, 1, 0, {}, { down: true });
await work(t0 + 1, 2, 0, { article: ["同文", "別の記事の本文。"] });
await work(t0 + 31, 1, 0, full);
await work(t0 + 32, 3, 0, { article: ["転載", article.text] });
await work(t0 + 33, 4, 0, { article: ["保留", "短い本文 キャッシュ設計"], research: [research([]), research([])], evaluation: { ...base, claims: [], steps: [], technical: false, measurements: [] } });
await work(t0 + 34, 5, 0, {});
await work(t0 + 35, 6, 0, {});
await work(t0 + 36, 7, 0, {});
await work(t0 + 37, 8, 0, {});
await work(t0 + 38, 9, 0, {});
await review();
await decide(4, "adopt");
await decide(4, "skip");
await decide(2, "skip");
await decide(1, "nothing");
await decide(1, "skill");
await decide(1, "skip");
await deliverDiscord(t0 + 40);
await deliverDiscord(t0 + 41, 429);
await deliverDiscord(t0 + 42, 403);
await deliverDiscord(t0 + 43, "network");
for (let i = 0; i < 4; i += 1) await deliverDiscord(t0 + 44 + i);
await deliverSlack(t0 + 50);
await deliverSlack(t0 + 51, "ratelimited");
await deliverSlack(t0 + 52, "not_in_channel");
await deliverSlack(t0 + 53, "network");
await memoria(t0 + 60, 500, {});
await memoria(t0 + 61, 200, { id: 5 });
await memoria(t0 + 120, 200, { id: 0 });
await memoria(t0 + 180, 200, { id: 5 });
await memoria(t0 + 240, 200, { id: 6 });
// 同じチャンネルの過去の採用記事と比べる。2 件目は段の途中で失敗し、次の回はそこから続ける
const second = { article: ["別の手順", "手順は速くなる。設定を変える。別の本文。"] };
let at = t0 + 300;
for (const id of [2, 5, 6, 7, 8, 9]) { sql.exec("UPDATE knowledge_flow_jobs SET retry_after=0"); done({ do: "sql", sql: "UPDATE knowledge_flow_jobs SET retry_after=0" }); break; }
await work(at, 1, 0);
await work(at + 1, 2, 0, { ...second, research: [research([s1])] });
exec("UPDATE knowledge_flow_jobs SET retry_after=9000000000 WHERE article_id NOT IN (2)");
exec("UPDATE knowledge_flow_jobs SET retry_after=0 WHERE article_id=2");
await work(at + 40, 2, 0, { ...second, research: [research([s1]), research([s2])], evaluation: { ...base, measurements: [measure(), measure({ scenario: "反例", control: 40, intervention: 100 })] } });
await decide(2, "retry");
await work(at + 80, 2, 1, { article: ["別の手順", "書き直した本文"] });
await work(at + 120, 2, 1);
await work(at + 160, 2, 1);
await work(at + 200, 2, 1);
await work(at + 240, 2, 1);
await work(at + 280, 2, 1);
await review();
setTask(2, "open");
await work(at + 320, 2, 1);
setTask(2, "blocked");
await work(at + 360, 2, 1);
setTask(2, "in_progress");
await work(at + 400, 2, 1, { article: ["別の手順", "手順は速くなる。設定を変える。"], research: [research([s1]), research([s2])], evaluation: base });
await decide(2, "adopt");
await work(at + 440, 2, 1);
await review();
await route("GET", "/");
out.steps = steps;
rmSync(root, { recursive: true, force: true });

// ---- 検索の純関数 ----
out.okf = { tags: [{ type: "setup", title: " 題 ", domain: "Game Dev", tags: ["#A", "a", "ＦＦ１４", " ", "b c", "4", "5", "6", "7", "8"], roles: [" PM ", "PM", "", "1", "2", "3", "4", "5"] }, { title: "あ".repeat(201), type: "変", domain: "", tags: [], roles: [] }, { title: "x", domain: null }].map((input) => ({ input, tags: okf.makeOkfTags(input) })),
  outputs: ['前 {"type":"plan","domain":null,"tags":["x"],"roles":[]} 後', '{"tags":["x"]}', '{"tags":[]}', '{"tags":"x"}', "x", "{", '{"tags":["x"],"domain":1}', '```json\n{"type":"x","tags":["Unity"],"extra":1}\n```'].map((output) => ({ output, tags: okf.parseLlmOkf(output, "題") })) };
out.commands = [["<@UB> ナレッジ検索  Unity　最適化\n手順", "UB"], ["<@UB>ナレッジ検索", "UB"], ["ナレッジ検索 x", "UB"], ["<@UB> <@U12> ナレッジ検索 <@W3> x", "UB"], ["<@UB> 検索 x", "UB"], ["<@UB> ナレッジ検索 x", null], ["<@UB> ナレッジ検索 " + "あ".repeat(250), "UB"], ["x <@UB> ナレッジ検索 y", "UB"], ["ナレッジ検索 <@UB> ｱｲｳ", "UB"]]
  .map(([text, bot]) => ({ text, bot, command: command.parseMentionCommand(text, bot) }));
out.workflow = [undefined, "", "  ", " a  b "].map((raw) => ({ raw: raw ?? null, command: command.parseWorkflowQuery(raw) }));
out.trialValues = ["12", "0", "-1", "1.5", "x", "", undefined].map((value) => ({ value: value ?? null, id: trial.parseTrialValue(value) }));

// ---- 検索 ----
const okfJson = JSON.stringify(okf.makeOkfTags({ type: "feature", title: "x", tags: ["unity"], roles: ["プログラマ"] }));
const seed = [
  `INSERT INTO notion_map_pages(page_id,root_id,title,url,path,depth,summary,keywords,fetched_at) VALUES ('p1','r','Unity 最適化の手引き','https://www.notion.so/p1','開発/Unity',1,'描画の負荷を減らす','["Unity","最適化"]',1),('p2','r','予定',NULL,'',1,NULL,'[]',1),('p3','r','壊れた語','javascript:alert(1)','x',1,'Unity の話','{',1)`,
  `INSERT INTO chat_knowledge_chunks(source_kind,doc_key,doc_type,seq,title,url,scope,body,fetched_at) VALUES ('ludiars','z/README','readme',0,'Pictor <b>','https://github.com/LUDIARS/Pictor?a=1&b=2','public','描画の仕組み',1),('ludiars','z/README','readme',1,'Pictor <b>','https://github.com/LUDIARS/Pictor?a=1&b=2','public','Vulkan の最適化',1),('ludiars','a/spec','spec',0,'仕様',NULL,'hq','Unity と音',1),('notion','notion:p1','notion-page',0,'n',NULL,'hq','本文の断片',1)`,
];
for (const statement of seed) sql.exec(statement);
out.seed = seed;
out.corpus = (await loadCorpus(db)).map((d) => ({ docKey: d.docKey, source: d.source, title: d.title, url: d.url, body: d.body, bodyHash: d.bodyHash, okf: d.intrinsicOkf }));
out.taggingPrompts = (await loadCorpus(db)).filter((d) => !d.intrinsicOkf).map((d) => ({ docKey: d.docKey, prompt: buildTaggingPrompt(d) }));

const searchSteps = [];
let script = [], runs = [], sent = [], failPost = 0;
const runner = async (prompt, options) => { runs.push({ prompt, model: options.model, timeoutMs: options.timeoutMs }); const next = script.shift() ?? { ok: false }; return { stdout: "", stderr: next.ok ? "" : "", ...next }; };
const runtime = buildKnowledgeSearchRuntime({ db, runner, nowSec: () => world.now, log: { warn: () => {} } });
const slackClient = {
  chat: { postMessage: async (args) => { if (failPost > 0) { failPost -= 1; throw new Error("channel_not_found"); } sent.push({ op: "post", ...args }); return { ts: `90.${sent.length}` }; }, postEphemeral: async (args) => { sent.push({ op: "ephemeral", ...args }); } },
  filesUploadV2: async (args) => { sent.push({ op: "file", channel: args.channel_id, thread_ts: args.thread_ts ?? null, comment: args.initial_comment, filename: args.file_uploads[0].filename, html: args.file_uploads[0].file.toString("utf8") }); },
};
const prompts = [];
const adapter = knowledgeSearchSlack({ runtime, client: slackClient, botUserId: () => "UBOT", isLaunchAllowed: (id) => id === "U1", spawner: { spawn: async (prompt) => { prompts.push(prompt); return { ok: true, pid: null }; } } });
const settle = async () => { for (let i = 0; i < 200; i += 1) await new Promise((resolve) => setImmediate(resolve)); };
const searchRows = () => ({ requests: sql.prepare("SELECT * FROM knowledge_search_requests ORDER BY id").all().map((r) => ({ ...r, error: r.error !== null })), tags: sql.prepare("SELECT * FROM knowledge_search_tags ORDER BY doc_key").all().map((r) => ({ ...r, okf: r.okf === null ? null : JSON.parse(r.okf) })) });
const searched = (stepOf) => { searchSteps.push({ now: world.now, ...stepOf, runs: runs.splice(0), sent: sent.splice(0), prompts: prompts.splice(0), rows: searchRows() }); };
const ask = async (event, given = [], fails = 0) => { script = [...given]; failPost = fails; const taken = adapter.onMessage("T1", event); await settle(); searched({ do: "ask", event, answers: given, fails, taken }); failPost = 0; world.now += 10; };
const step2 = async (input, given = []) => { script = [...given]; const result = await adapter.onFunction(input).then((value) => ({ value }), (error) => ({ error: error.message })); searched({ do: "function", input, answers: given, result }); world.now += 10; };
const press = async (value, userId) => { await adapter.onTrialAction({ actionId: "knowledge_search_trial", value, userId, channelId: "C1", threadTs: "5.0" }); searched({ do: "press", value, user: userId }); };
const tag = async (given) => { script = [...given]; const tagged = await runtime.tagTick(); searched({ do: "tag", answers: given, tagged }); world.now += 10; };
const okAnswer = (value) => ({ ok: true, stdout: typeof value === "string" ? value : JSON.stringify(value) });
const reply1 = { summary: "一行目\n\n 二行目 \n三行目\n四行目", roles: [{ role: " プログラマ ", skills: ["Unity", " ", "a", "b", "c", "d", "e"], technical: [] }, { role: "PM", skills: [], technical: [] }, { role: "デザイナー", technical: ["<色>"] }], sources: [2, 9, 2, 1] };
const asked = (n, text, more = {}) => ({ type: "message", user: "U1", channel: "C1", ts: `${n}.0`, text, ...more });
await tag([okAnswer(okfJson), okAnswer("{}")]);
await tag([okAnswer("{}")]);
await tag([{ ok: false }]);
await tag([okAnswer(okfJson)]);
await ask(asked(1, "<@UBOT> ナレッジ検索 Unity 最適化"), [okAnswer(reply1)]);
await ask(asked(1, "<@UBOT> ナレッジ検索 Unity 最適化"), [okAnswer(reply1)]);
await ask(asked(2, "<@UBOT> ナレッジ検索", { thread_ts: "1.5" }));
await ask(asked(3, "<@UBOT> ナレッジ検索 Kubernetes"));
await ask(asked(4, "<@UBOT> ナレッジ検索 Unity"), [okAnswer("壊れた")]);
await ask(asked(5, "<@UBOT> ナレッジ検索 描画の負荷"), [okAnswer({ summary: "短い" })], 1);
await ask(asked(6, "<@UBOT> ナレッジ検索 描画の負荷"), [okAnswer({ summary: " \n ", sources: [1] })]);
await ask(asked(7, "<@UBOT> ナレッジ検索 描画の負荷"), [okAnswer({ summary: "x", sources: [1.5] })]);
await ask(asked(8, "ただの投稿"));
await ask(asked(9, "<@UBOT> ナレッジ検索 x", { subtype: "message_changed" }));
await ask(asked(10, "<@UBOT> ナレッジ検索 x", { bot_id: "B" }));
await ask(asked(11, "<@UBOT> ナレッジ検索 x", { user: "UBOT" }));
await step2({ executionId: "F1", query: "手順 設定", channelId: "C5", userId: "U7" }, [okAnswer(reply1)]);
await step2({ executionId: "F1", query: "手順 設定", channelId: "C5", userId: "U7" });
await step2({ executionId: "F2", query: "", channelId: "C5" });
await step2({ executionId: "F3", query: "x" });
await press("1", "U1");
await press("1", "U2");
await press("3", "U1");
await press("x", "U1");
out.search = searchSteps;

process.stdout.write(`${JSON.stringify(out)}\n`);
