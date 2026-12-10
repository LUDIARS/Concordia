import type Database from "better-sqlite3";
import type { DbPort } from "../db/port/types.js";
import { makeRawTestDbPort } from "../../tests/helpers/db.js";
import { ChannelType, type Client, type Message, type MessageReaction, type User } from "discord.js";
import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import { seedJobs } from "../knowledge-flow/article-ledger.js";
import { startThreadDelivery } from "../knowledge-flow/thread-delivery.js";
import { watchedChannels } from "../knowledge-flow/watched-channels.js";
import { discordArticleFlow, type DiscordArticleFlowOptions } from "./knowledge-flow.js";

const guild = "123456789012345678";
const channel = "223456789012345678";
const post = "323456789012345678";
const threadId = "423456789012345678";

function message(text = "https://example.org/a", extra: Record<string, unknown> = {}) {
  return {
    id: post, guildId: guild, channelId: channel, content: text, partial: false,
    channel: { type: ChannelType.GuildText, isThread: () => false },
    author: { id: "author", bot: false }, client: { user: { id: "bot" } }, ...extra,
  } as unknown as Message;
}
const inThread = (type: ChannelType, extra: Record<string, unknown> = {}) => message("https://example.org/a", {
  channelId: threadId, channel: { type, parentId: channel, isThread: () => true }, ...extra,
});
const reaction = (target: Message, emoji = "📚") =>
  ({ emoji: { id: null, name: emoji }, message: target }) as unknown as MessageReaction;
const person = (id = "manager", bot = false) => ({ id, bot, username: id, globalName: null }) as unknown as User;

describe("📚 starts the knowledge flow (slack-knowledge-flow.md KF-9 / KF-10)", () => {
  let db: Database.Database;
  let port: DbPort;
  beforeEach(() => { ({ db, port } = makeRawTestDbPort()); });
  afterEach(() => { vi.useRealTimers(); });

  async function setup(options: Partial<DiscordArticleFlowOptions> = {}, client = {} as Client) {
    const flow = await discordArticleFlow(port, client, guild, {
      subsidiary: false, log: () => {},
      isIntakeUserAllowed: (id) => id !== "staff", ...options,
    });
    return { flow };
  }
  const receipts = () => db.prepare("SELECT channel,thread_ts,duplicate FROM knowledge_flow_receipts ORDER BY rowid").all();
  const count = (table: string) => (db.prepare("SELECT COUNT(*) AS n FROM " + table).get() as { n: number }).n;

  it("accepts a post in a channel that is not watched and replies in the thread of that post", async () => {
    const send = vi.fn(async () => {});
    const startThread = vi.fn(async () => ({ send, isThread: () => true, parentId: channel }));
    const client = { channels: { fetch: async () => ({
      guildId: guild, isTextBased: () => true,
      messages: { fetch: async () => ({ thread: null, hasThread: false, startThread }) },
    }) } } as unknown as Client;
    const { flow } = await setup({}, client);
    await flow.react(reaction(message()), person());
    vi.useFakeTimers();
    expect(receipts()).toEqual([{ channel: `discord:${guild}:${channel}`, thread_ts: `post:${channel}:${post}`, duplicate: 0 }]);
    const stop = flow.startDelivery(() => {});
    await vi.advanceTimersByTimeAsync(2500);
    expect(startThread).toHaveBeenCalledTimes(1);
    expect(send).toHaveBeenCalledWith({ content: "記事 #1 を受け付けました。ナレッジとして取り込みます。", allowedMentions: { parse: [] } });
    await stop();
  });

  it("keeps a public thread post in the same thread", async () => {
    await (await setup()).flow.react(reaction(inThread(ChannelType.PublicThread)), person());
    expect(receipts()).toEqual([{ channel: `discord:${guild}:${channel}`, thread_ts: `thread:${threadId}`, duplicate: 0 }]);
  });

  it("takes a private thread only when that thread is watched", async () => {
    const { flow } = await setup();
    await flow.react(reaction(inThread(ChannelType.PrivateThread)), person());
    expect(count("knowledge_flow_articles")).toBe(0);
    await watchedChannels(port).change({ platform: "discord", team: guild, channel: threadId }, true);
    await flow.react(reaction(inThread(ChannelType.PrivateThread)), person());
    expect(receipts()).toEqual([{ channel: `discord:${guild}:${threadId}`, thread_ts: `thread:${threadId}`, duplicate: 0 }]);
  });

  it("ignores a person below manager without registering them anywhere", async () => {
    const { flow } = await setup();
    await flow.react(reaction(message()), person("staff"));
    expect(count("knowledge_flow_articles")).toBe(0);
    expect(count("knowledge_flow_notifications")).toBe(0);
  });

  it("denies everyone when the permission check is not wired", async () => {
    await (await setup({ isIntakeUserAllowed: undefined })).flow.react(reaction(message()), person());
    expect(count("knowledge_flow_articles")).toBe(0);
  });

  it("makes one article, one job and one reply when several people react to the same post", async () => {
    const { flow } = await setup();
    await flow.react(reaction(message()), person("first"));
    await flow.react(reaction(message()), person("second"));
    await flow.react(reaction(message()), person("first"));
    await seedJobs(port);
    expect(count("knowledge_flow_articles")).toBe(1);
    expect(count("knowledge_flow_jobs")).toBe(1);
    expect(count("knowledge_flow_receipts")).toBe(1);
    expect(count("knowledge_flow_notifications")).toBe(1);
  });

  it("reports the same URL shared in another post as a duplicate of the article", async () => {
    const { flow } = await setup();
    await flow.react(reaction(message()), person());
    await flow.react(reaction(message("again https://example.org/a#part", { id: "523456789012345678" })), person());
    expect(count("knowledge_flow_articles")).toBe(1);
    expect(db.prepare("SELECT text FROM knowledge_flow_notifications ORDER BY rowid").all()[1]).toEqual({ text: "重複 · 記事 #1" });
  });

  it("ignores subsidiary bots, other guilds and bot reactors", async () => {
    await (await setup({ subsidiary: true })).flow.react(reaction(message()), person());
    const { flow } = await setup();
    await flow.react(reaction(message("https://example.org/a", { guildId: "999999999999999999" })), person());
    await flow.react(reaction(message()), person("helper", true));
    expect(count("knowledge_flow_articles")).toBe(0);
  });

  it("ignores bot and webhook posts and posts without an article URL", async () => {
    const { flow } = await setup();
    await flow.react(reaction(message("https://example.org/a", { author: { id: "b", bot: true } })), person());
    await flow.react(reaction(message("https://example.org/a", { webhookId: "hook" })), person());
    await flow.react(reaction(message("no link")), person());
    expect(count("knowledge_flow_articles")).toBe(0);
    expect(count("knowledge_flow_notifications")).toBe(0);
  });

  it("does not fetch anything for another emoji, and fetches a partial post for 📚", async () => {
    const full = message();
    const fetch = vi.fn(async () => full);
    const partial = { guildId: guild, partial: true, fetch } as unknown as Message;
    const { flow } = await setup();
    await flow.react(reaction(partial, "👀"), person());
    expect(fetch).not.toHaveBeenCalled();
    await flow.react(reaction(partial), person());
    expect(count("knowledge_flow_articles")).toBe(1);
  });

  it("leaves a watched post alone while automatic intake is off, but keeps it out of the normal ingress", async () => {
    const watches = watchedChannels(port);
    await watches.change({ platform: "discord", team: guild, channel }, true);
    const { flow } = await setup();
    expect(watches.autoReceive()).toBe(false);
    await flow.receive(message());
    expect(flow.monitored(message())).toBe(channel);
    expect(count("knowledge_flow_articles")).toBe(0);
    await flow.react(reaction(message()), person());
    expect(count("knowledge_flow_receipts")).toBe(1);
  });

  it("takes watched posts while automatic intake is on and does not reply again for 📚", async () => {
    const watches = watchedChannels(port);
    await watches.change({ platform: "discord", team: guild, channel }, true);
    const { flow } = await setup();
    await watches.setAutoReceive(true);
    await flow.receive(message());
    await flow.react(reaction(message()), person());
    expect(count("knowledge_flow_receipts")).toBe(1);
    expect(count("knowledge_flow_notifications")).toBe(1);
    await watches.setAutoReceive(false);
    await flow.receive(message("https://example.org/later", { id: "623456789012345678" }));
    expect(count("knowledge_flow_articles")).toBe(1);
  });
});
