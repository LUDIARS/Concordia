import Database from "better-sqlite3";
import { ChannelType, type Message } from "discord.js";
import { afterEach, beforeEach, expect, it, vi } from "vitest";
import { teamDiscussionAnswerMigration } from "../db/team-discussion-answer-migration.js";
import { discussionNotionPage } from "../team-discussion-conversation/answer-settings.js";
import { discordDiscussionAnswers } from "./team-discussion-answer.js";

const rootId = "42839cbfbab981779c27db37e9730f75";
const childId = "42839cbfbab9812bb516fbb37a8ba853";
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
    INSERT INTO teams VALUES('team','category');
    INSERT INTO team_surfaces VALUES('team','企画相談','ideas'),('team','チーム相談','other'),('team','AI通知','alerts');`);
  teamDiscussionAnswerMigration.up(db);
});
afterEach(() => db.close());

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
  const fetch = vi.fn();
  const channelId = options.channelId ?? "ideas";
  const type = options.type ?? ChannelType.GuildText;
  const isThread = type === ChannelType.PublicThread || type === ChannelType.PrivateThread;
  const message = { id, guildId: "guild", channelId, author: { bot: false }, inGuild: () => true,
    mentions: { users: [] }, content: "クリックの効果を確認してもらえますか", editedTimestamp: null,
    channel: { id: channelId, type, isThread: () => isThread, parentId: "category",
      parent: { id: "ideas", parentId: "category" }, messages: { fetch } }, reply, ...overrides } as unknown as Message;
  fetch.mockResolvedValue(message);
  return { message, fetch, reply };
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
  expect(discussionNotionPage(null, "team")).toBeNull();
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
  await restarted.receive(post("14").message);
  expect(worker.run).toHaveBeenCalledTimes(3);
  worker.run.mockResolvedValueOnce(successful("none"));
  await restarted.receive(post("15", {}, { channelId: "other" }).message);
  expect(worker.run).toHaveBeenCalledTimes(4);
  worker.advance(1);
  await restarted.receive(source.message);
  expect(worker.run).toHaveBeenCalledTimes(4);
  expect(source.reply).toHaveBeenCalledTimes(1);
  worker.run.mockResolvedValueOnce(successful("none"));
  await restarted.receive(post("16").message);
  expect(worker.run).toHaveBeenCalledTimes(5);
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
  expect(source.reply).not.toHaveBeenCalled();
});
