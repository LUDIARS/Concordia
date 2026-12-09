import { describe, it, expect, beforeEach } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { makeSlackMessageMapRepo, type SlackMessageMapRepo } from "./message-map-repo.js";

describe("slack_message_map repo", () => {
  let repo: SlackMessageMapRepo;
  beforeEach(() => {
    const db = makeTestDb();
    repo = makeSlackMessageMapRepo(testDbPort(db));
  });

  it("put → findChatId で逆引き", async () => {
    await repo.put("C1", "111.222", 42);
    expect(await repo.findChatId("C1", "111.222")).toBe(42);
  });

  it("未登録 / 別チャンネルは null", async () => {
    await repo.put("C1", "111.222", 42);
    expect(await repo.findChatId("C1", "999.000")).toBeNull();
    expect(await repo.findChatId("C2", "111.222")).toBeNull();
  });

  it("同一 (channel, ts) の put は chat_message_id を上書き", async () => {
    await repo.put("C1", "111.222", 42);
    await repo.put("C1", "111.222", 99);
    expect(await repo.findChatId("C1", "111.222")).toBe(99);
  });
});
