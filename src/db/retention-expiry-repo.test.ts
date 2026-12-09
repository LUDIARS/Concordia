import { beforeEach, describe, expect, it } from "vitest";

import { makeTestDbPort } from "../../tests/helpers/db.js";
import { RetentionExpiryRepo } from "./retention-expiry-repo.js";

// ID はすべて架空の値。 時刻: 秒の表は 1_000 秒を境に、 ms の表は 1_000_000 ms を境に新旧を分ける。
const CUTOFF_MS = 1_000_000;
const OLD_SEC = 100;
const NEW_SEC = 10_000;

let db: ReturnType<typeof makeTestDbPort>["db"];
let repo: RetentionExpiryRepo;
const one = <T>(sql: string, ...args: unknown[]): T => db.prepare(sql).get(...args) as T;

beforeEach(() => {
  const opened = makeTestDbPort();
  db = opened.db;
  repo = new RetentionExpiryRepo(opened.port);
});

function chat(text: string, ts: number, meta: Record<string, unknown> | null): number {
  return Number(db.prepare(`INSERT INTO chat_messages (channel, author_label, ts, text, metadata) VALUES ('ops', 'a', ?, ?, ?)`)
    .run(ts, text, meta === null ? null : JSON.stringify(meta)).lastInsertRowid);
}

function conversationInput(messageId: string, createdAt: number, state = "received", deliveredAt: number | null = null): void {
  db.prepare(
    `INSERT OR IGNORE INTO conversations (conversation_id, platform, guild_id, thread_id, owner_session_id, generation, state, created_at, updated_at)
     VALUES ('c1', 'discord', 'g', 't', 's1', 1, 'active', 1, 1)`,
  ).run();
  db.prepare(
    `INSERT INTO conversation_inputs (conversation_id, platform_message_id, author_id, author_label, intent, text,
       received_generation, state, created_at, updated_at, delivered_at)
     VALUES ('c1', ?, '100000000000000001', 'label', 'instruction', '本文', 1, ?, ?, ?, ?)`,
  ).run(messageId, state, createdAt, createdAt, deliveredAt);
}

describe("RetentionExpiryRepo chat_messages", () => {
  it("clears old bodies of every author (AI and bot posts quote people) in chunks, keeping new ones", async () => {
    const human = chat("人の発言", OLD_SEC, { discord_user_id: "1" });
    const bot = chat("Bot の投稿 (引用を含む)", OLD_SEC, { source: "patrol" });
    const noMeta = chat("metadata 無し", OLD_SEC, null);
    const fresh = chat("新しい発言", NEW_SEC, { discord_user_id: "1" });
    expect(await repo.redactChatBodies(CUTOFF_MS, 2, 5)).toBe(2);
    expect(await repo.redactChatBodies(CUTOFF_MS, 10, 5)).toBe(1);
    expect(await repo.redactChatBodies(CUTOFF_MS, 10, 5)).toBe(0);
    const text = (id: number) => one<{ text: string }>(`SELECT text FROM chat_messages WHERE id = ?`, id).text;
    expect([text(human), text(bot), text(noMeta), text(fresh)]).toEqual(["", "", "", "新しい発言"]);
    expect(JSON.parse(one<{ metadata: string }>(`SELECT metadata FROM chat_messages WHERE id = ?`, human).metadata))
      .toEqual({ discord_user_id: "1", redacted: "retention_expired", redacted_at: 5 });
  });

  it("strips platform ids from old metadata", async () => {
    const id = chat("", OLD_SEC, { discord_user_id: "1", discord_message_id: "2", source: "discord" });
    chat("", NEW_SEC, { discord_user_id: "1" });
    expect(await repo.stripChatIds(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.stripChatIds(CUTOFF_MS, 10)).toBe(0);
    expect(JSON.parse(one<{ metadata: string }>(`SELECT metadata FROM chat_messages WHERE id = ?`, id).metadata)).toEqual({ source: "discord" });
  });
});

describe("RetentionExpiryRepo conversation_inputs", () => {
  it("clears bodies by age, delivered bodies earlier, and authors by the metadata period", async () => {
    conversationInput("1", 100_000);
    conversationInput("2", 10_000_000);
    conversationInput("3", 10_000_000, "delivered", 500_000);
    expect(await repo.redactConversationBodies(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.redactDeliveredConversationBodies(CUTOFF_MS, 10)).toBe(1);
    const texts = db.prepare(`SELECT platform_message_id AS id, text FROM conversation_inputs ORDER BY id`).all();
    expect(texts).toEqual([{ id: "1", text: null }, { id: "2", text: "本文" }, { id: "3", text: null }]);
    expect(await repo.stripConversationAuthors(CUTOFF_MS, 10)).toBe(1);
    expect(one<{ author_id: string; author_label: string | null }>(`SELECT author_id, author_label FROM conversation_inputs WHERE platform_message_id = '1'`))
      .toEqual({ author_id: "expired", author_label: null });
  });
});

describe("RetentionExpiryRepo other stores", () => {
  it("clears finished delegation prompts but keeps running ones", async () => {
    const insert = db.prepare(
      `INSERT INTO delegation_runs (id, call_name, target_provider, rendered_prompt, prompt_file_path, status, created_at)
       VALUES (?, 'c', 'claude', '依頼文', 'p.md', ?, ?)`,
    );
    insert.run("done", "completed", 100);
    insert.run("running", "running", 100);
    insert.run("recent", "completed", 10_000_000);
    expect(await repo.clearDelegationPrompts(CUTOFF_MS, 10)).toBe(1);
    const prompts = db.prepare(`SELECT id, rendered_prompt FROM delegation_runs ORDER BY id`).all();
    expect(prompts).toEqual([
      { id: "done", rendered_prompt: "" }, { id: "recent", rendered_prompt: "依頼文" }, { id: "running", rendered_prompt: "依頼文" },
    ]);
  });

  it("clears subsidiary request texts, closed consultation intakes and knowledge search questions", async () => {
    db.prepare(
      `INSERT INTO subsidiary_requests (id, subsidiary_id, platform, platform_user_id, user_label, instruction, decision, guard_raw, created_at)
       VALUES ('sr', 'glab', 'discord', '1', 'A', '依頼', 'deny', 'raw', 100)`,
    ).run();
    db.prepare(
      `INSERT INTO private_consultations (id, department_id, requester_user_id, status, intake_json, closed_at, created_at, updated_at)
       VALUES ('closed', 'd', '1', 'closed', '{"t":1}', 100, 1, 1), ('open', 'd', '2', 'open', '{"t":2}', NULL, 1, 1)`,
    ).run();
    db.exec(`CREATE TABLE IF NOT EXISTS knowledge_search_requests (
      id INTEGER PRIMARY KEY, request_key TEXT NOT NULL UNIQUE, channel TEXT NOT NULL, thread_ts TEXT,
      user_id TEXT, query TEXT NOT NULL, state TEXT NOT NULL, hits INTEGER NOT NULL DEFAULT 0,
      error TEXT, trial_context TEXT, received_at INTEGER NOT NULL, finished_at INTEGER)`);
    db.prepare(`INSERT INTO knowledge_search_requests (request_key, channel, user_id, query, state, received_at) VALUES ('k', 'C', 'U1', '質問', 'answered', 100)`).run();

    expect(await repo.clearSubsidiaryRequests(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.clearClosedConsultationIntakes(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.clearKnowledgeSearchRequests(CUTOFF_MS, 10)).toBe(1);
    expect(one(`SELECT instruction, guard_raw, user_label FROM subsidiary_requests`)).toEqual({ instruction: "", guard_raw: "", user_label: "" });
    expect(db.prepare(`SELECT id, intake_json FROM private_consultations ORDER BY id`).all())
      .toEqual([{ id: "closed", intake_json: "{}" }, { id: "open", intake_json: '{"t":2}' }]);
    expect(one(`SELECT query, user_id FROM knowledge_search_requests`)).toEqual({ query: "", user_id: null });
  });

  it("treats a missing lazily-created table as nothing to do", async () => {
    expect(await repo.clearKnowledgeSearchRequests(CUTOFF_MS, 10)).toBe(0);
  });

  it("deletes old reactions, message map rows, federation outbox rows and erasure log rows", async () => {
    db.prepare(`INSERT INTO chat_message_reactions (message_id, discord_user_id, kind, ts) VALUES (1, '1', 'a', ?), (1, '2', 'a', ?)`).run(OLD_SEC, NEW_SEC);
    db.prepare(`INSERT INTO discord_message_map (discord_message_id, chat_message_id, ts) VALUES ('1', 1, ?), ('2', 2, ?)`).run(OLD_SEC, NEW_SEC);
    db.prepare(`INSERT INTO federation_outbox (site_id, payload, created_at) VALUES ('s', '{}', ?), ('s', '{}', ?)`).run(OLD_SEC, NEW_SEC);
    db.prepare(`INSERT INTO privacy_erasure_log (kind, platform, counts_json, created_at) VALUES ('person_erase', 'discord', '{}', 100), ('person_erase', 'discord', '{}', 10000000)`).run();
    expect(await repo.deleteReactions(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.deleteDiscordMessageMap(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.deleteFederationOutbox(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.deleteErasureLog(CUTOFF_MS, 10)).toBe(1);
    for (const table of ["chat_message_reactions", "discord_message_map", "federation_outbox", "privacy_erasure_log"]) {
      expect(one<{ c: number }>(`SELECT COUNT(*) c FROM ${table}`).c, table).toBe(1);
    }
  });
});

describe("RetentionExpiryRepo consult-api sessions", () => {
  function consultSession(id: string, startedAt: number, status: string, provider = "consult-api"): void {
    db.prepare(
      `INSERT INTO sessions (id, provider, repo_path, host, started_at, last_seen_at, status, metadata)
       VALUES (?, ?, '/cw', 'h', ?, ?, ?, ?)`,
    ).run(id, provider, startedAt, startedAt, status, JSON.stringify({
      discord_requester_user_id: "100000000000000001",
      subsidiary_id: "sub1",
      consult_api: { vendor: "anthropic", requester: { platform: "discord", id: "100000000000000001" }, org_budget: { person_id: "p1", company_id: "sub1" } },
    }));
  }
  const meta = (id: string) => JSON.parse(one<{ metadata: string }>(`SELECT metadata FROM sessions WHERE id = ?`, id).metadata);

  it("drops the raw requester ids of old finished consult-api sessions and keeps the budget mark", async () => {
    consultSession("old", OLD_SEC, "ended");
    consultSession("old-active", OLD_SEC, "active");
    consultSession("new", NEW_SEC, "ended");
    consultSession("cli", OLD_SEC, "ended", "claude-code");
    expect(await repo.stripConsultApiRequesterIds(CUTOFF_MS, 10)).toBe(1);
    expect(await repo.stripConsultApiRequesterIds(CUTOFF_MS, 10)).toBe(0);
    expect(meta("old")).toEqual({ subsidiary_id: "sub1", consult_api: { vendor: "anthropic", org_budget: { person_id: "p1", company_id: "sub1" } } });
    for (const id of ["old-active", "new", "cli"]) expect(meta(id).discord_requester_user_id, id).toBe("100000000000000001");
  });
});
