import { setTimeout as sleep } from "node:timers/promises";
import Database from "better-sqlite3";
import { ChannelType, type Guild, type Message } from "discord.js";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { teamDiscussionAnswerMigration } from "../db/team-discussion-answer-migration.js";
import { discussionNotionPage } from "../team-discussion-conversation/answer-settings.js";
import { discordDiscussionAnswers } from "./team-discussion-answer.js";
import { readTeamDiscussionHistory } from "./team-discussion-history.js";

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
const notion = (id: string, title: string, text: string, children: object[] = []) =>
  successful(JSON.stringify({ status: "ok", page: { id, title, text, children } }));
const successful = (stdout: string) => ({ ok: true, stdout, stderr: "" });
const rooted = () => notion(rootId, "チーム", `# チーム資料\n## ${summaryTitle}\n${excerpt}\n### 詳細\nテスト対象\n## 別資料\n対象外の情報`);
const grounded = () => successful(JSON.stringify({ answer: "クリックでコインが増えます。", excerpts: [excerpt], followUp: null }));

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
  const options = { db, guildId: "guild", ownsTeam: () => true, getConfig: () => JSON.stringify({ team: rootId }),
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
  expect(source.react.mock.invocationCallOrder[0]).toBeLessThan(worker.run.mock.invocationCallOrder[1]!);
  expect(worker.run.mock.calls[2]?.[0]).toContain(excerpt);
  expect(worker.run.mock.calls[2]?.[0]).not.toContain("対象外の情報");
  expect(source.fetch).toHaveBeenCalledWith({ message: "1", force: true });
  expect(source.reply).toHaveBeenCalledExactlyOnceWith(expect.objectContaining({ content: expect.stringContaining(excerpt),
    allowedMentions: { parse: [], repliedUser: false }, failIfNotExists: true, nonce: "1", enforceNonce: true }));
  expect(source.reply.mock.calls[0]?.[0].content).toContain("最終判断は当事者にお願いします");
  expect(db.prepare("SELECT attempted_at, reply_id FROM team_discussion_answer_receipts WHERE message_id='1'").get())
    .toEqual({ attempted_at: 100_000, reply_id: "reply-1" });
});

it("reads the named child when needed and shows related material alongside a gap", async () => {
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>()
    .mockResolvedValueOnce(successful("ai"))
    .mockResolvedValueOnce(notion(rootId, "チーム", "root", [{ id: childId, title: summaryTitle }]))
    .mockResolvedValueOnce(notion(childId, summaryTitle, excerpt))
    .mockResolvedValueOnce(successful(JSON.stringify({ answer: null, excerpts: [excerpt], followUp: "コインの上限を確認する。" })));
  const worker = fixture({ run });
  const source = post("2");
  await worker.receive(source.message);
  expect(run.mock.calls[2]?.[0]).toContain(childId);
  expect(source.reply.mock.calls[0]?.[0].content).toContain("Notion のまとめには記載がありません");
  expect(source.reply.mock.calls[0]?.[0].content).toContain("コインの上限を確認する");
  expect(source.reply.mock.calls[0]?.[0].content).toContain(excerpt);
  expect(source.reply.mock.calls[0]?.[0].content).not.toContain("最終判断");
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
  expect(discussionNotionPage(null, "team_63cc334401314b27bc28d48a4697b2c3")).toBe(rootId);
  expect(discussionNotionPage(null, "team_8d0db01580324225a753b541b6c7542e")).toBe(childId);
  expect(discussionNotionPage(null, clickerTestTeam)).toBe(clickerTestPage);
  expect(discussionNotionPage("{}", clickerTestTeam)).toBeNull();
  expect(discussionNotionPage(null, "team")).toBeNull();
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
      answer: null, excerpts: [excerpt], followUp: "継続する目的を確認する。", opinion: "短期目標があると続けやすいと思います。",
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

  const recovered = await readTeamDiscussionHistory(db, guild, clickerTestTeam, () => false, now);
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
  expect(answer).toContain(`Notion の該当箇所\n${excerpt}\n\nAI の意見\n短期目標があると続けやすいと思います。`);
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
      answer: "コインが増えます。", excerpts: [excerpt], followUp: null, opinion: "資料にない意見",
    })));
  const source = post("27");
  await worker.receive(source.message);
  expect(source.reply.mock.calls[0]?.[0].content).toContain("最終判断は当事者にお願いします");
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
  ["invented excerpt", [successful("ai"), rooted(), successful(JSON.stringify({ answer: "推測", excerpts: ["存在しない一文"], followUp: null }))], 1],
] as const)("does not reply on %s", async (_label, results, warnings) => {
  const run = vi.fn<Parameters<typeof discordDiscussionAnswers>[0]["run"]>();
  for (const result of results) run.mockResolvedValueOnce(result);
  const worker = fixture({ run });
  const source = post("11");
  await worker.receive(source.message);
  expect(run).toHaveBeenCalledTimes(results.length);
  expect(source.reply).not.toHaveBeenCalled();
  expect(worker.warn).toHaveBeenCalledTimes(warnings);
  if (results[0].stdout === "ai") {
    expect(source.react).toHaveBeenCalledExactlyOnceWith("🤖");
  } else {
    expect(source.react).not.toHaveBeenCalled();
  }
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
  expect(worker.run).toHaveBeenCalledTimes(2);
  await ordinaryReceipt;
  expect(ordinary.react).not.toHaveBeenCalled();
  const lastReceipt = worker.receive(last.message);
  try {
    expect(worker.run).toHaveBeenCalledTimes(3);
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
    expect(worker.run).toHaveBeenCalledTimes(1);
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
  const stop = worker.stop();
  expect(run.mock.calls[0]?.[1].signal?.aborted).toBe(true);
  finish(successful("ai"));
  await Promise.all([receive, stop]);
  expect(run).toHaveBeenCalledTimes(1);
  expect(source.react).not.toHaveBeenCalled();
  expect(source.reply).not.toHaveBeenCalled();
});
