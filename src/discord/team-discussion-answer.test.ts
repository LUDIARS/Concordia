import { setTimeout as sleep } from "node:timers/promises";
import Database from "better-sqlite3";
import { ChannelType, type Guild, type Message } from "discord.js";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { teamDiscussionAnswerMigration } from "../db/team-discussion-answer-migration.js";
import { discussionNotionSources } from "../team-discussion-conversation/answer-settings.js";
import { discordDiscussionAnswers } from "./team-discussion-answer.js";
import { readTeamDiscussionHistory } from "./team-discussion-history.js";
import { testDbPort } from "../../tests/helpers/db.js";

vi.mock("node:timers/promises", async importOriginal => {
  const timers = await importOriginal<typeof import("node:timers/promises")>();
  return { ...timers, setTimeout: vi.fn(timers.setTimeout) };
});

const rootId = "42839cbfbab981779c27db37e9730f75";
const childId = "42839cbfbab9812bb516fbb37a8ba853";
const clickerTestTeam = "team_7af03a43ec0a4de9a3e4196bfdb104bf";
const clickerTestPage = "42839cbfbab981b88b7ef654ff7b18a0";
const dayMs = 86_400_000;
const summaryTitle = "AIまとめ（企画案・提案・仕様）";
const excerpt = "仕様の断片 4：クリックでコインが増える。";
const cite = (pageId = rootId, text = excerpt) => ({ pageId, text });
const notion = (id: string, title: string, text: string, children: object[] = []) =>
  successful(JSON.stringify({ status: "ok", page: { id, title, text, children } }));
const successful = (stdout: string) => ({ ok: true, stdout, stderr: "" });
const rooted = () => notion(rootId, "チーム", `# チーム資料\n## ${summaryTitle}\n${excerpt}\n### 詳細\nテスト対象\n## 別資料\n対象外の情報`);
const grounded = () => successful(JSON.stringify({ answer: "クリックでコインが増えます。", excerpts: [cite()] }));

let db: Database.Database;
beforeEach(() => {
  db = new Database(":memory:");
  db.exec(`CREATE TABLE teams(id TEXT PRIMARY KEY, discord_category_id TEXT);
    CREATE TABLE team_surfaces(team_id TEXT, surface TEXT, channel_id TEXT);
    CREATE TABLE team_discussion_messages(team_id,channel_id,message_id,author_id,content,revision,
      guild_id,surface_id,created_at,attachments_json TEXT NOT NULL,PRIMARY KEY(team_id,message_id));
    INSERT INTO teams VALUES('team','category');
    INSERT INTO team_surfaces VALUES('team','企画相談','ideas'),('team','チーム相談','other'),('team','AI通知','alerts');`);
  teamDiscussionAnswerMigration.up(db);
});
afterEach(() => {
  vi.mocked(sleep).mockReset();
  db.close();
});

function fixture(overrides: Partial<Parameters<typeof discordDiscussionAnswers>[0]> = {}) {
  let now = 100_000;
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful("human")).mockResolvedValueOnce(rooted()).mockResolvedValueOnce(grounded());
  const warn = vi.fn();
  const options = { db, dbPort: testDbPort(db), guildId: "guild", ownsTeam: () => true, getConfig: () => JSON.stringify({ team: rootId }),
    run, warn, now: () => now, ...overrides };
  return { ...discordDiscussionAnswers(options), run, warn, advance: (elapsed: number) => { now += elapsed; },
    restart: () => discordDiscussionAnswers(options) };
}

function post(id: string, overrides: object = {}, options: { channelId?: string; type?: ChannelType } = {}) {
  const reply = vi.fn().mockResolvedValue({ id: `reply-${id}` });
  const react = vi.fn().mockResolvedValue({});
  const fetch = vi.fn();
  const channelId = options.channelId ?? "ideas";
  const type = options.type ?? ChannelType.GuildText;
  const isThread = type === ChannelType.PublicThread || type === ChannelType.PrivateThread;
  const message = { id, guildId: "guild", channelId, author: { id: "human", bot: false }, inGuild: () => true,
    mentions: { users: [] }, content: "クリックの効果を確認してもらえますか", editedTimestamp: null,
    channel: { id: channelId, type, isThread: () => isThread, parentId: "category",
      parent: { id: "ideas", parentId: "category" }, messages: { fetch } }, react, reply, ...overrides } as unknown as Message;
  fetch.mockResolvedValue(message);
  return { message, fetch, react, reply };
}

it("uses live Notion summary excerpts for a human-facing Discord reply and stores its receipt", async () => {
  const worker = fixture();
  const source = post("1", {}, { channelId: "thread", type: ChannelType.PublicThread });
  await Promise.all([worker.receive(source.message), worker.receive(source.message)]);
  expect(worker.run).toHaveBeenCalledTimes(3);
  expect(worker.run).toHaveBeenNthCalledWith(1, expect.stringContaining("応答や判断"),
    expect.objectContaining({ conversationOnly: true, recordPrompt: false }));
  expect(worker.run).toHaveBeenNthCalledWith(2, expect.stringContaining(rootId), expect.objectContaining({
    allowedTools: expect.arrayContaining(["mcp__claude_ai_Notion__notion-fetch"]), recordPrompt: false,
  }));
  expect(source.react).toHaveBeenCalledExactlyOnceWith("🤖");
  expect(source.react.mock.invocationCallOrder[0]).toBeGreaterThan(worker.run.mock.invocationCallOrder[2]!);
  expect(source.react.mock.invocationCallOrder[0]).toBeLessThan(source.reply.mock.invocationCallOrder[0]!);
  expect(worker.run.mock.calls[2]?.[0]).toContain(excerpt);
  expect(worker.run.mock.calls[2]?.[0]).not.toContain("対象外の情報");
  expect(source.fetch).toHaveBeenCalledWith({ message: "1", force: true });
  expect(source.reply).toHaveBeenCalledExactlyOnceWith(expect.objectContaining({ content: expect.stringContaining(excerpt),
    allowedMentions: { parse: [], repliedUser: false }, failIfNotExists: true, nonce: "1", enforceNonce: true }));
  expect(source.reply.mock.calls[0]?.[0].content).toContain(`Notion の該当箇所\nチーム\n${excerpt}`);
  expect(db.prepare("SELECT attempted_at, reply_id FROM team_discussion_answer_receipts WHERE message_id='1'").get())
    .toEqual({ attempted_at: 100_000, reply_id: "reply-1" });
});

it("reads the named child and omits the unsupported part of a mixed question", async () => {
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful("ai"))
    .mockResolvedValueOnce(notion(rootId, "チーム", "root", [{ id: childId, title: summaryTitle }]))
    .mockResolvedValueOnce(notion(childId, summaryTitle, excerpt))
    .mockResolvedValueOnce(successful(JSON.stringify({
      answer: "クリックでコインが増えます。", excerpts: [cite(childId)], followUp: "コインの上限を確認する。",
    })));
  const worker = fixture({ run });
  const source = post("2");
  await worker.receive(source.message);
  expect(run.mock.calls[2]?.[0]).toContain(childId);
  expect(source.reply.mock.calls[0]?.[0].content)
    .toBe(`クリックでコインが増えます。\n\nNotion の該当箇所\n${summaryTitle}\n${excerpt}\n<https://www.notion.so/${childId}>`);
  expect(run.mock.calls[3]?.[0]).not.toContain("followUp");
});

it("searches the configured roots and cites a course article by title", async () => {
  const courseRoot = "42439cbfbab9803fbc58cae11c3e51f3";
  const otherRoot = "42839cbfbab981a88b7ef654ff7b18a0";
  const article = "32539cbfbab982558c8d8123b6eaa077";
  const outside = "32539cbfbab982558c8d8123b6eaa078";
  const quote = "手に入れた資源を使って次の生産を増やす。";
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful("ai")).mockResolvedValueOnce(rooted())
    .mockResolvedValueOnce(successful(JSON.stringify({ articles: [
      { id: outside, title: "範囲外", text: "範囲外の本文", ancestorIds: [outside] },
      { id: article, title: "メカニクスのはなし", text: quote, ancestorIds: [courseRoot] },
    ] })))
    .mockResolvedValueOnce(successful(JSON.stringify({
      answer: "拡大再生産は資源を次の生産に使う仕組みです。", excerpts: [cite(article, quote)],
      opinion: "投資の選択を面白くできると思います。",
    })));
  const worker = fixture({ run, getConfig: () => JSON.stringify({ team: {
    summaryPageId: rootId, rootPageIds: [courseRoot, otherRoot],
  } }) });
  const question = "拡大再生産について Claude はどう思う？";
  const source = post("36", { content: question });
  await worker.receive(source.message);
  expect(run).toHaveBeenCalledTimes(4);
  expect(run.mock.calls[2]?.[0]).toContain(JSON.stringify({ question, rootPageIds: [courseRoot, otherRoot] }));
  expect(run.mock.calls[2]?.[1]).toMatchObject({ recordPrompt: false, allowedTools: [
    "mcp__claude_ai_Notion__notion-fetch", "mcp__claude_ai_Notion__notion-search",
    "mcp__claude_ai_Notion__notion-query-data-sources",
  ] });
  expect(run.mock.calls[3]?.[0]).toContain(excerpt);
  expect(run.mock.calls[3]?.[0]).toContain(quote);
  expect(run.mock.calls[3]?.[0]).not.toContain("範囲外の本文");
  expect(source.reply.mock.calls[0]?.[0].content).toContain(`メカニクスのはなし\n${quote}\n<https://www.notion.so/${article}>\n\nAI の意見`);
});

it("cites scoped cached wiki text alongside the summary and appends at most three references", async () => {
  const wikiRoot = "37ee328c2b5b4a488bbb35f02f34f2ca";
  const outside = "32539cbfbab982558c8d8123b6eaa078";
  const page = "32539cbfbab982558c8d8123b6eaa077";
  const cachedPage = `cache:notion:${page}`;
  const quote = "経済設計では再投資の効果と待ち時間を比較する。";
  const book = "Rules of Play";
  db.exec(`CREATE TABLE notion_map_pages (page_id TEXT, root_id TEXT, title TEXT, url TEXT, path TEXT, summary TEXT, keywords TEXT);
    CREATE TABLE chat_knowledge_chunks (source_kind TEXT, doc_key TEXT, seq INTEGER, body TEXT);`);
  const addPage = db.prepare("INSERT INTO notion_map_pages VALUES (?, ?, ?, ?, ?, ?, ?)");
  const url = `https://wiki.example/${page}`;
  const cachedTitle = "経済設計の Wiki";
  addPage.run(page, wikiRoot, cachedTitle, url, "📓 ゲーム開発攻略ページ > 経済設計", "地図要約", '["再投資"]');
  addPage.run(outside, childId, "対象外のゲーム開発攻略ページ", null, "📓 ゲーム開発攻略ページ > 経済設計", "範囲外の要約", '["再投資"]');
  const addChunk = db.prepare("INSERT INTO chat_knowledge_chunks VALUES ('notion', ?, ?, ?)");
  addChunk.run(`notion:${page}`, 1, `参考書は『${book}』。`);
  addChunk.run(`notion:${page}`, 0, quote);
  addChunk.run(`notion:${outside}`, 0, "再投資の範囲外キャッシュ");
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful("human")).mockResolvedValueOnce(rooted())
    .mockResolvedValueOnce(successful(JSON.stringify({
      answer: "再投資の効果と待ち時間を比較できます。", excerpts: [cite(cachedPage, quote), cite()], references: [
        { title: book, relevance: "重複する一般提案", sourcePageId: null },
        { title: "The Art of Game Design", relevance: "設計の観点を整理する", sourcePageId: null },
        { title: "架空の資料", relevance: "本文で確認できない", sourcePageId: cachedPage },
        { title: book, relevance: "ゲームの仕組みを整理する", sourcePageId: cachedPage },
        { title: "Game Design Workshop", relevance: "試作の手順を確認する", sourcePageId: null },
        { title: "A Theory of Fun for Game Design", relevance: "学習の設計を見る", sourcePageId: null },
      ],
    })));
  const worker = fixture({ run, getConfig: () => JSON.stringify({ team: { summaryPageId: rootId, localNotionRootPageIds: [wikiRoot] } }) });
  const source = post("40", { content: "経済設計で再投資をどう考えますか？" });
  await worker.receive(source.message);
  expect(run).toHaveBeenCalledTimes(3);
  const [prompt, options] = run.mock.calls[2]!;
  expect(options).toMatchObject({ conversationOnly: true, recordPrompt: false });
  expect(prompt).toContain(JSON.stringify(`${quote}\n参考書は『${book}』。`));
  expect(prompt).toContain(excerpt);
  expect(prompt).not.toContain("範囲外キャッシュ");
  expect(source.reply.mock.calls[0]?.[0].content).toContain(`資料の該当箇所\n${cachedTitle}\n${quote}\n<${url}>`);
  expect(source.reply.mock.calls[0]?.[0].content.split("\n\n").at(-1)).toBe([
    "参考になりそうな資料",
    `- ${book}（資料: ${cachedTitle}） — ゲームの仕組みを整理する`,
    "- The Art of Game Design（一般の提案） — 設計の観点を整理する",
    "- Game Design Workshop（一般の提案） — 試作の手順を確認する",
  ].join("\n"));
  expect(db.prepare("SELECT count(*) FROM chat_knowledge_chunks").pluck().get()).toBe(3);
});

it.each(["human", "ai"])("never sends a references-only reply to a %s question", async audience => {
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful(audience)).mockResolvedValueOnce(rooted())
    .mockResolvedValueOnce(successful(JSON.stringify({
      answer: null, excerpts: [], opinion: null,
      references: [{ title: "Rules of Play", relevance: "ルール設計を確認する", sourcePageId: null }],
    })));
  const worker = fixture({ run });
  const source = post("41");
  await worker.receive(source.message);
  expect(source.react).not.toHaveBeenCalled();
  expect(source.reply).not.toHaveBeenCalled();
});

it("does not start article search when configured roots change during the summary read", async () => {
  let setting = JSON.stringify({ team: { summaryPageId: rootId, rootPageIds: [childId] } });
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful("human"))
    .mockImplementationOnce(async () => {
      setting = JSON.stringify({ team: rootId });
      return rooted();
    });
  const worker = fixture({ run, getConfig: () => setting });
  const source = post("37");
  await worker.receive(source.message);
  expect(run).toHaveBeenCalledTimes(2);
  expect(source.react).not.toHaveBeenCalled();
  expect(source.reply).not.toHaveBeenCalled();
});

it("skips unmapped teams, private threads, other guilds and nonhuman or edited posts", async () => {
  const worker = fixture();
  const excluded = [post("3", { author: { bot: true } }), post("4", { webhookId: "hook" }),
    post("5", { system: true }), post("6", { editedTimestamp: 1 }), post("7", { guildId: "foreign" }),
    post("8", {}, { channelId: "private", type: ChannelType.PrivateThread }), post("9", {}, { channelId: "alerts" })];
  await Promise.all(excluded.map(source => worker.receive(source.message)));
  expect(worker.run).not.toHaveBeenCalled();
  const unmapped = fixture({ getConfig: () => "{}" });
  await unmapped.receive(post("10").message);
  expect(unmapped.run).not.toHaveBeenCalled();
  expect(discussionNotionSources(null, "team_63cc334401314b27bc28d48a4697b2c3")).toEqual({
    summaryPageId: rootId, rootPageIds: [], localNotionRootPageIds: [], includeKnowledgeFlow: false,
  });
  expect(discussionNotionSources(null, "team_8d0db01580324225a753b541b6c7542e")?.summaryPageId).toBe(childId);
  expect(discussionNotionSources(null, clickerTestTeam)?.summaryPageId).toBe(clickerTestPage);
  expect(discussionNotionSources("{}", clickerTestTeam)).toBeNull();
  expect(discussionNotionSources(null, "team")).toBeNull();
  expect(discussionNotionSources(JSON.stringify({ team: {
    summaryPageId: rootId, rootPageIds: ["32539CBF-BAB9-8255-8C8D-8123B6EAA077", "32539cbfbab982558c8d8123b6eaa077"],
    localNotionRootPageIds: ["37EE328C-2B5B-4A48-8BBB-35F02F34F2CA", "37ee328c2b5b4a488bbb35f02f34f2ca"], includeKnowledgeFlow: true,
  } }), "team")).toEqual({
    summaryPageId: rootId, rootPageIds: ["32539cbfbab982558c8d8123b6eaa077"],
    localNotionRootPageIds: ["37ee328c2b5b4a488bbb35f02f34f2ca"], includeKnowledgeFlow: true,
  });
});

it("answers recent unreserved Clicker-Test posts after history, once across a restart", async () => {
  db.prepare("INSERT INTO teams VALUES(?, 'test-category')").run(clickerTestTeam);
  db.prepare("INSERT INTO team_surfaces VALUES(?, '企画相談', 'test-ideas')").run(clickerTestTeam);
  const now = 2 * dayMs;
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful("none"))
    .mockResolvedValueOnce(successful("ai"))
    .mockResolvedValueOnce(notion(clickerTestPage, summaryTitle, excerpt))
    .mockResolvedValueOnce(successful(JSON.stringify({
      answer: null, excerpts: [], opinion: "短期目標があると続けやすいと思います。",
    })));
  const worker = fixture({ run, getConfig: () => null, now: () => now });
  const archived = vi.fn().mockResolvedValue({ hasMore: false, threads: { values: () => [], last: () => undefined } });
  const channel = { id: "test-ideas", parentId: "test-category", type: ChannelType.GuildText, isThread: () => false,
    threads: { fetchActive: async () => ({ threads: new Map() }), fetchArchived: archived } };
  const duringHistory = (id: string, createdTimestamp: number, content: string, overrides: object = {}) =>
    post(id, { channel, createdTimestamp, content, ...overrides }, { channelId: channel.id });
  const older = duringHistory("21", now - dayMs - 1, "期限外の投稿");
  const ordinary = duringHistory("22", now - dayMs, "境界上の通常投稿", { editedTimestamp: now - dayMs + 1 });
  const reserved = duringHistory("23", now - dayMs + 1, "確保済み");
  const question = duringHistory("24", now - 1, "Claude は目標についてどう思う？");
  const bot = duringHistory("25", now - 1, "Bot の投稿", { author: { id: "bot", bot: true } });
  const future = duringHistory("26", now + 1, "対象より後の投稿");
  db.prepare("INSERT INTO team_discussion_answer_receipts(message_id, channel_id, team_id) VALUES(?, ?, ?)")
    .run(reserved.message.id, channel.id, clickerTestTeam);
  const messages = [question, reserved, ordinary, older, bot, future];
  const fetchHistory = vi.fn().mockImplementation(async (options: { message?: string }) => {
    if (options.message) return messages.find(source => source.message.id === options.message)?.message;
    return new Map(messages.map(source => [source.message.id, source.message]));
  });
  Object.assign(channel, { messages: { fetch: fetchHistory } });
  const guild = { channels: { fetch: async () => channel } } as unknown as Guild;

  const recovered = await readTeamDiscussionHistory(testDbPort(db), guild, clickerTestTeam, () => false, now);
  expect(archived).toHaveBeenCalledOnce();
  expect(run).not.toHaveBeenCalled();
  expect(recovered.map(message => message.id)).not.toContain(older.message.id);
  expect(db.prepare("SELECT message_id FROM team_discussion_messages WHERE message_id='21'").get()).toBeDefined();
  await worker.recover(clickerTestTeam, recovered);
  expect(run).toHaveBeenCalledTimes(4);
  expect(run.mock.calls[0]?.[0]).toContain(ordinary.message.content);
  expect(run.mock.calls[1]?.[0]).toContain(question.message.content);
  expect(run.mock.calls[2]?.[0]).toContain(clickerTestPage);
  expect(run.mock.calls[3]?.[0]).toContain("意見を求められた場合だけ");
  const answer = question.reply.mock.calls[0]?.[0].content;
  expect(answer).toBe("AI の意見\n短期目標があると続けやすいと思います。");
  expect(question.react).toHaveBeenCalledExactlyOnceWith("🤖");
  expect(ordinary.react).not.toHaveBeenCalled();
  expect(ordinary.reply).not.toHaveBeenCalled();
  await worker.stop();
  await worker.restart().recover(clickerTestTeam, recovered);
  expect(run).toHaveBeenCalledTimes(4);
  expect(question.react).toHaveBeenCalledTimes(1);
  expect(question.reply).toHaveBeenCalledOnce();
});

it("does not expose an opinion field in a reply to a human", async () => {
  const worker = fixture();
  worker.run.mockReset().mockResolvedValueOnce(successful("human")).mockResolvedValueOnce(rooted())
    .mockResolvedValueOnce(successful(JSON.stringify({
      answer: "コインが増えます。", excerpts: [cite()], opinion: "資料にない意見",
    })));
  const source = post("27");
  await worker.receive(source.message);
  expect(source.reply.mock.calls[0]?.[0].content).not.toContain("資料にない意見");
});

it("cancels a recovered reply waiting on the channel cooldown", async () => {
  const worker = fixture();
  const source = post("28", { createdTimestamp: 99_000 });
  db.prepare("INSERT INTO team_discussion_answer_receipts(message_id, channel_id, team_id, attempted_at) VALUES(?, ?, ?, ?)")
    .run("previous", source.message.channelId, "team", 99_000);
  let generated!: () => void;
  const generation = new Promise<void>(resolve => { generated = resolve; });
  worker.run.mockReset().mockResolvedValueOnce(successful("human")).mockResolvedValueOnce(rooted())
    .mockImplementationOnce(async () => {
      generated();
      return grounded();
    });
  const recovery = worker.recover("team", [source.message]);
  await generation;
  await Promise.resolve();
  expect(source.fetch).not.toHaveBeenCalled();
  await worker.stop();
  await recovery;
  expect(source.reply).not.toHaveBeenCalled();
  expect(db.prepare("SELECT attempted_at FROM team_discussion_answer_receipts WHERE message_id='28'").get())
    .toEqual({ attempted_at: null });
});

it.each([
  ["ordinary post", [successful("none")], 0],
  ["bad classifier output", [successful("unexpected")], 1],
  ["Notion failure", [successful("ai"), { ...rooted(), ok: false }], 1],
  ["generation failure", [successful("ai"), rooted(), { ...grounded(), ok: false }], 1],
  ["invented excerpt", [successful("ai"), rooted(), successful(JSON.stringify({ answer: "推測", excerpts: [cite(rootId, "存在しない一文")] }))], 1],
  ["quotation attributed to the wrong page", [successful("ai"), rooted(), successful(JSON.stringify({ answer: "推測", excerpts: [cite(childId)] }))], 1],
  ["an AI question without evidence or opinion", [successful("ai"), rooted(), successful(JSON.stringify({ answer: null, excerpts: [], opinion: null }))], 0],
  ["a human question with only an opinion", [successful("human"), rooted(), successful(JSON.stringify({
    answer: null, excerpts: [cite()], opinion: "人の代わりに決める",
  }))], 0],
] as const)("does not reply on %s", async (_label, results, warnings) => {
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>();
  for (const result of results) run.mockResolvedValueOnce(result);
  const worker = fixture({ run });
  const source = post("11");
  await worker.receive(source.message);
  expect(run).toHaveBeenCalledTimes(results.length);
  expect(source.reply).not.toHaveBeenCalled();
  expect(worker.warn).toHaveBeenCalledTimes(warnings);
  expect(source.react).not.toHaveBeenCalled();
});

it("continues to reply when adding the reaction fails", async () => {
  const worker = fixture();
  const source = post("29");
  source.react.mockRejectedValueOnce(new Error("Discord reaction unavailable"));
  await worker.receive(source.message);
  expect(worker.warn).toHaveBeenCalledExactlyOnceWith(expect.stringContaining("reaction failed"));
  expect(source.reply).toHaveBeenCalledOnce();
});

it("classifies each post immediately and sends in order even when a later answer is prepared first", async () => {
  const worker = fixture();
  const first = post("31");
  const ordinary = post("32");
  const last = post("33");
  let finishFirst!: (result: ReturnType<typeof successful>) => void;
  const firstClassification = new Promise<ReturnType<typeof successful>>(resolve => { finishFirst = resolve; });
  let finishCooldown!: () => void;
  const cooldown = new Promise<void>(resolve => { finishCooldown = resolve; });
  vi.mocked(sleep).mockReturnValueOnce(cooldown);
  worker.run.mockReset()
    .mockReturnValueOnce(firstClassification)
    .mockResolvedValueOnce(successful("none"))
    .mockResolvedValueOnce(successful("human"))
    .mockResolvedValueOnce(rooted())
    .mockResolvedValueOnce(grounded())
    .mockResolvedValueOnce(rooted())
    .mockResolvedValueOnce(grounded());

  const firstReceipt = worker.receive(first.message);
  const ordinaryReceipt = worker.receive(ordinary.message);
  await expect.poll(() => worker.run.mock.calls.length).toBe(2);
  await ordinaryReceipt;
  expect(ordinary.react).not.toHaveBeenCalled();
  const lastReceipt = worker.receive(last.message);
  try {
    await expect.poll(() => worker.run.mock.calls.length).toBeGreaterThanOrEqual(3);
    await expect.poll(() => worker.run.mock.calls.length).toBe(5);
    expect(last.react).toHaveBeenCalledExactlyOnceWith("🤖");
    expect(last.fetch).not.toHaveBeenCalled();
    expect(last.reply).not.toHaveBeenCalled();

    finishFirst(successful("human"));
    await firstReceipt;
    await expect.poll(() => vi.mocked(sleep).mock.calls[0]?.[0]).toBe(60_000);
    expect(first.reply).toHaveBeenCalledOnce();
    expect(last.reply).not.toHaveBeenCalled();

    expect(last.fetch).not.toHaveBeenCalled();
    worker.advance(60_000);
    finishCooldown();
    await lastReceipt;
    expect(last.reply).toHaveBeenCalledOnce();
    expect(last.reply.mock.invocationCallOrder[0]).toBeGreaterThan(first.reply.mock.invocationCallOrder[0]!);
  } finally {
    finishFirst(successful("none"));
    finishCooldown();
    await worker.stop();
  }
});

it("reacts to a live question during cooldown while another channel can send", async () => {
  const worker = fixture();
  const waiting = post("34");
  const independent = post("35", {}, { channelId: "other" });
  let finishCooldown!: () => void;
  const cooldown = new Promise<void>(resolve => { finishCooldown = resolve; });
  vi.mocked(sleep).mockReturnValueOnce(cooldown);
  db.prepare("INSERT INTO team_discussion_answer_receipts(message_id, channel_id, team_id, attempted_at) VALUES(?, ?, ?, ?)")
    .run("previous", waiting.message.channelId, "team", 99_000);
  worker.run
    .mockResolvedValueOnce(successful("human"))
    .mockResolvedValueOnce(rooted())
    .mockResolvedValueOnce(grounded());

  const pending = worker.receive(waiting.message);
  try {
    await expect.poll(() => worker.run.mock.calls.length).toBeGreaterThanOrEqual(1);
    await expect.poll(() => vi.mocked(sleep).mock.calls[0]?.[0]).toBe(59_000);
    expect(waiting.react).toHaveBeenCalledExactlyOnceWith("🤖");
    expect(waiting.fetch).not.toHaveBeenCalled();

    await worker.receive(independent.message);
    expect(independent.reply).toHaveBeenCalledOnce();
    expect(waiting.reply).not.toHaveBeenCalled();

    worker.advance(59_000);
    finishCooldown();
    await pending;
    expect(waiting.reply).toHaveBeenCalledOnce();
  } finally {
    finishCooldown();
    await worker.stop();
  }
});

it("blocks delivery when the message is edited during generation", async () => {
  const worker = fixture();
  const source = post("12");
  source.fetch.mockResolvedValue({ ...source.message, editedTimestamp: 101_000 });
  await worker.receive(source.message);
  expect(source.reply).not.toHaveBeenCalled();
});

it("keeps an unknown send reserved across a worker restart and applies cooldown per channel", async () => {
  const worker = fixture();
  const source = post("13");
  source.reply.mockRejectedValueOnce(new Error("Discord acknowledgement timed out"));
  await worker.receive(source.message);
  expect(worker.warn).toHaveBeenCalledWith(expect.stringContaining("outcome unknown"));
  expect(db.prepare("SELECT attempted_at, reply_id FROM team_discussion_answer_receipts WHERE message_id='13'").get())
    .toEqual({ attempted_at: 100_000, reply_id: null });
  await worker.stop();
  const restarted = worker.restart();
  worker.advance(59_999);
  worker.run.mockResolvedValueOnce(successful("none"));
  await restarted.receive(post("14").message);
  expect(worker.run).toHaveBeenCalledTimes(4);
  worker.run.mockResolvedValueOnce(successful("none"));
  await restarted.receive(post("15", {}, { channelId: "other" }).message);
  expect(worker.run).toHaveBeenCalledTimes(5);
  worker.advance(1);
  await restarted.receive(source.message);
  expect(worker.run).toHaveBeenCalledTimes(5);
  expect(source.reply).toHaveBeenCalledTimes(1);
  worker.run.mockResolvedValueOnce(successful("none"));
  await restarted.receive(post("16").message);
  expect(worker.run).toHaveBeenCalledTimes(6);
});

it("stops during classification without starting a Notion read", async () => {
  let finish: (result: ReturnType<typeof successful>) => void = () => undefined;
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>().mockImplementationOnce(() =>
    new Promise(resolve => { finish = resolve; }));
  const worker = fixture({ run });
  const source = post("17");
  const receive = worker.receive(source.message);
  await expect.poll(() => run.mock.calls.length).toBe(1);
  const stop = worker.stop();
  expect(run.mock.calls[0]?.[1].signal?.aborted).toBe(true);
  finish(successful("ai"));
  await Promise.all([receive, stop]);
  expect(run).toHaveBeenCalledTimes(1);
  expect(source.react).not.toHaveBeenCalled();
  expect(source.reply).not.toHaveBeenCalled();
});
