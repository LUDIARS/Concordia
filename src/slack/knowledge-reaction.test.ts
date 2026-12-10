import type Database from "better-sqlite3";
import type { DbPort } from "../db/port/types.js";
import { makeRawTestDbPort } from "../../tests/helpers/db.js";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { createAutoArticleInbox, createRequestedArticleInbox } from "../knowledge-flow/article-triggers.js";
import { watchedChannels } from "../knowledge-flow/watched-channels.js";
import { initializeArticleReceipts } from "../knowledge-flow/slack-receipt.js";
import {
  isSlackKnowledgeReaction,
  receiveSlackKnowledgeReaction,
  type SlackKnowledgeReactionDeps,
} from "./knowledge-reaction.js";

const event = { user: "U1", reaction: "books", item: { type: "message", channel: "C", ts: "2" } };
const posted = { ts: "2", user: "A", text: "<https://example.org/a|article>" };

describe("Slack books reaction starts the knowledge flow (KF-9)", () => {
  let db: Database.Database;
  let port: DbPort;
  // 本番では Slack の bot が起動時に台帳を用意する (initializeLedger)。
  beforeEach(async () => { ({ db, port } = makeRawTestDbPort()); await initializeArticleReceipts(port); });

  function setup(over: Partial<SlackKnowledgeReactionDeps> = {}) {
    const fetchMessages = vi.fn(async () => [posted]);
    const deps: SlackKnowledgeReactionDeps = {
      receive: createRequestedArticleInbox(port), botUserId: "BOT", fetchMessages,
      isIntakeUserAllowed: (id) => id !== "STAFF", log: () => {}, ...over,
    };
    return { deps, fetchMessages };
  }
  const receipts = () => db.prepare("SELECT team,channel,message_ts,thread_ts FROM knowledge_flow_receipts").all();

  it("claims only the books reaction on a message", () => {
    expect(isSlackKnowledgeReaction(event)).toBe(true);
    expect(isSlackKnowledgeReaction({ ...event, reaction: "eyes" })).toBe(false);
    expect(isSlackKnowledgeReaction({ ...event, item: { type: "file" } })).toBe(false);
  });

  it("accepts a post once, however many people react", async () => {
    const { deps } = setup();
    await receiveSlackKnowledgeReaction(deps, "T", event);
    await receiveSlackKnowledgeReaction(deps, "T", { ...event, user: "U2" });
    expect(receipts()).toEqual([{ team: "T", channel: "C", message_ts: "2", thread_ts: "2" }]);
    expect(db.prepare("SELECT channel,thread FROM knowledge_flow_notifications").all()).toEqual([{ channel: "C", thread: "2" }]);
  });

  it("picks the reacted reply out of its thread and answers in that thread", async () => {
    const { deps } = setup({
      fetchMessages: async () => [
        { ts: "1", user: "A", text: "https://example.org/parent" },
        { ...posted, thread_ts: "1" },
      ],
    });
    await receiveSlackKnowledgeReaction(deps, "T", event);
    expect(receipts()).toEqual([{ team: "T", channel: "C", message_ts: "2", thread_ts: "1" }]);
    expect(db.prepare("SELECT url FROM knowledge_flow_articles").all()).toEqual([{ url: "https://example.org/a" }]);
  });

  it("ignores a person below manager without registering them anywhere", async () => {
    const { deps, fetchMessages } = setup();
    await receiveSlackKnowledgeReaction(deps, "T", { ...event, user: "STAFF" });
    expect(fetchMessages).not.toHaveBeenCalled();
    expect(receipts()).toEqual([]);
  });

  it("ignores the bot itself and bot or webhook posts", async () => {
    const { deps, fetchMessages } = setup();
    await receiveSlackKnowledgeReaction(deps, "T", { ...event, user: "BOT" });
    expect(fetchMessages).not.toHaveBeenCalled();
    await receiveSlackKnowledgeReaction({ ...deps, fetchMessages: async () => [{ ...posted, bot_id: "B" }] }, "T", event);
    await receiveSlackKnowledgeReaction({ ...deps, fetchMessages: async () => [{ ...posted, subtype: "bot_message" }] }, "T", event);
    await receiveSlackKnowledgeReaction({ ...deps, fetchMessages: async () => [{ ...posted, user: "BOT" }] }, "T", event);
    expect(receipts()).toEqual([]);
  });

  it("propagates a failed fetch so the event is not acknowledged", async () => {
    const { deps } = setup({ fetchMessages: async () => { throw new Error("ratelimited"); } });
    await expect(receiveSlackKnowledgeReaction(deps, "T", event)).rejects.toThrow("ratelimited");
  });

  it("takes watched channel posts automatically only while the setting is on", async () => {
    const watches = watchedChannels(port);
    await watches.ready;
    const save = createAutoArticleInbox(port, ["T/C"], () => false, () => watches.autoReceive());
    const shared = { channel: "C", ts: "3", user: "A", text: "https://example.org/auto" };
    await save("T", "e1", shared, null);
    expect(receipts()).toEqual([]);
    await watches.setAutoReceive(true);
    await save("T", "e2", shared, null);
    expect(receipts()).toHaveLength(1);
  });
});
