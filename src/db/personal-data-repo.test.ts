import { beforeEach, describe, expect, it } from "vitest";

import { makeTestDb } from "../../tests/helpers/db.js";
import { PersonalDataRepo } from "./personal-data-repo.js";

// ID はすべて架空の値。
const ALICE = "100000000000000001";
const BOB = "100000000000000002";
const THREAD = "200000000000000001";
const OTHER_THREAD = "200000000000000002";

let db: ReturnType<typeof makeTestDb>;
let repo: PersonalDataRepo;

beforeEach(() => {
  db = makeTestDb();
  repo = new PersonalDataRepo(db);
});

function chat(input: { text: string; ts?: number; meta?: Record<string, unknown> | null; author?: string }): number {
  return Number(db.prepare(
    `INSERT INTO chat_messages (channel, author_label, ts, text, metadata) VALUES ('ops', ?, ?, ?, ?)`,
  ).run(input.author ?? "someone", input.ts ?? 1_000, input.text, input.meta === null ? null : JSON.stringify(input.meta ?? {})).lastInsertRowid);
}

function sessionMessage(source: string, content: string): number {
  return Number(db.prepare(
    `INSERT INTO session_messages (session_id, ts, author_type, author_label, author_platform, content, metadata)
     VALUES ('s1', 1, 'user', 'Alice', 'discord', ?, ?)`,
  ).run(content, JSON.stringify({ inject_source: source, inject_is_cc: false })).lastInsertRowid);
}

function injectEvent(source: string, text: string): number {
  return Number(db.prepare(`INSERT INTO session_events (session_id, ts, kind, payload) VALUES ('s1', 1, 'inject', ?)`)
    .run(JSON.stringify({ text, source })).lastInsertRowid);
}

function conversationInput(messageId: string, author: string, text: string, createdAt = 1_000): void {
  db.prepare(
    `INSERT OR IGNORE INTO conversations (conversation_id, platform, guild_id, thread_id, owner_session_id, generation, state, created_at, updated_at)
     VALUES ('c1', 'discord', 'g', ?, 's1', 1, 'active', 1, 1)`,
  ).run(THREAD);
  db.prepare(
    `INSERT INTO conversation_inputs (conversation_id, platform_message_id, author_id, author_label, intent, text,
       received_generation, state, created_at, updated_at)
     VALUES ('c1', ?, ?, 'label', 'instruction', ?, 1, 'delivered', ?, ?)`,
  ).run(messageId, author, text, createdAt, createdAt);
}

const one = <T>(sql: string, ...args: unknown[]): T => db.prepare(sql).get(...args) as T;

describe("PersonalDataRepo.redactDiscordMessages", () => {
  it("clears the body of the deleted message everywhere it was stored and keeps the rows", () => {
    const chatId = chat({ text: "秘密の相談", meta: { source: "discord", discord_user_id: ALICE, discord_message_id: "301" } });
    const keptChat = chat({ text: "残る発言", meta: { source: "discord", discord_user_id: ALICE, discord_message_id: "302" } });
    const sm = sessionMessage(`discord:${ALICE}:${THREAD}:301`, "「Alice」さんからの指示: 秘密の相談");
    const smOtherThread = sessionMessage(`discord:${ALICE}:${OTHER_THREAD}:301`, "別スレッドの同じ番号");
    const ev = injectEvent(`discord:${ALICE}:${THREAD}:301`, "秘密の相談");
    conversationInput("301", ALICE, "秘密の相談");
    db.prepare(`INSERT INTO discord_message_map (discord_message_id, chat_message_id, ts) VALUES ('301', ?, 1)`).run(chatId);

    const counts = repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["301"] }, 5_000);

    expect(counts).toEqual({ chat_messages: 1, session_messages: 1, session_events: 1, conversation_inputs: 1, discord_message_map: 1 });
    const redactedChat = one<{ text: string; metadata: string }>(`SELECT text, metadata FROM chat_messages WHERE id = ?`, chatId);
    expect(redactedChat.text).toBe("");
    expect(JSON.parse(redactedChat.metadata)).toMatchObject({ discord_message_id: "301", redacted: "source_deleted", redacted_at: 5_000 });
    expect(one<{ text: string }>(`SELECT text FROM chat_messages WHERE id = ?`, keptChat).text).toBe("残る発言");
    expect(one<{ content: string }>(`SELECT content FROM session_messages WHERE id = ?`, sm).content).toBe("");
    expect(one<{ content: string }>(`SELECT content FROM session_messages WHERE id = ?`, smOtherThread).content).toBe("別スレッドの同じ番号");
    const payload = JSON.parse(one<{ payload: string }>(`SELECT payload FROM session_events WHERE id = ?`, ev).payload);
    expect(payload).toMatchObject({ text: "", source: `discord:${ALICE}:${THREAD}:301`, redacted: "source_deleted" });
    expect(one<{ text: string | null }>(`SELECT text FROM conversation_inputs WHERE platform_message_id = '301'`).text).toBeNull();
  });

  it("is idempotent and handles bulk deletes", () => {
    chat({ text: "a", meta: { discord_user_id: ALICE, discord_message_id: "401" } });
    chat({ text: "b", meta: { discord_user_id: BOB, discord_message_id: "402" } });
    expect(repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["401", "402", "401"] }).chat_messages).toBe(2);
    expect(repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["401", "402"] }).chat_messages).toBe(0);
  });

  it("follows the federation source format (discord:<uid>:<message>) and attachment-only messages", () => {
    const relayed = sessionMessage(`discord:${ALICE}:701`, "拠点から転送された指示");
    const attachmentOnly = Number(db.prepare(
      `INSERT INTO session_messages (session_id, ts, author_type, author_label, author_platform, content, attachments, metadata)
       VALUES ('s1', 1, 'user', 'Alice', 'discord', '', '[{"name":"a.png"}]', ?)`,
    ).run(JSON.stringify({ inject_source: `discord:${ALICE}:${THREAD}:702` })).lastInsertRowid);
    const counts = repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["701", "702"] });
    expect(counts.session_messages).toBe(2);
    expect(one<{ content: string }>(`SELECT content FROM session_messages WHERE id = ?`, relayed).content).toBe("");
    expect(one<{ attachments: string | null }>(`SELECT attachments FROM session_messages WHERE id = ?`, attachmentOnly).attachments).toBeNull();
  });

  it("only touches conversation inputs from Discord conversations", () => {
    db.prepare(
      `INSERT INTO conversations (conversation_id, platform, guild_id, thread_id, owner_session_id, generation, state, created_at, updated_at)
       VALUES ('slack-c', 'slack', 'T', 'C', 's1', 1, 'active', 1, 1)`,
    ).run();
    db.prepare(
      `INSERT INTO conversation_inputs (conversation_id, platform_message_id, author_id, intent, text, received_generation, state, created_at, updated_at)
       VALUES ('slack-c', '801', 'U1', 'instruction', 'Slack の入力', 1, 'delivered', 1, 1)`,
    ).run();
    expect(repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["801"] }).conversation_inputs).toBe(0);
    expect(one<{ text: string }>(`SELECT text FROM conversation_inputs WHERE platform_message_id = '801'`).text).toBe("Slack の入力");
  });

  it("records the deletion with counts only, and only when something was stored", () => {
    repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["999"] });
    expect(one<{ c: number }>(`SELECT COUNT(*) c FROM privacy_erasure_log`).c).toBe(0);
    chat({ text: "a", meta: { discord_user_id: ALICE, discord_message_id: "901" } });
    repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["901"] });
    const row = one<{ kind: string; platform: string; counts_json: string }>(`SELECT kind, platform, counts_json FROM privacy_erasure_log`);
    expect(row).toMatchObject({ kind: "message_delete", platform: "discord" });
    expect(row.counts_json).not.toContain(ALICE);
    expect(row.counts_json).not.toContain("901");
  });

  it("rejects ids that could act as SQL LIKE wildcards", () => {
    expect(() => repo.redactDiscordMessages({ channelId: "%", messageIds: ["1"] })).toThrow(/invalid channel id/);
    expect(() => repo.redactDiscordMessages({ channelId: THREAD, messageIds: ["1_"] })).toThrow(/invalid message id/);
  });
});

describe("PersonalDataRepo export / erase", () => {
  beforeEach(() => {
    chat({ text: "Alice の発言", author: "Alice", meta: { discord_user_id: ALICE, discord_message_id: "601" } });
    chat({ text: "Bob の発言", author: "Bob", meta: { discord_user_id: BOB, discord_message_id: "602" } });
    sessionMessage(`discord:${ALICE}:${THREAD}:601`, "Alice の指示");
    sessionMessage(`discord:${ALICE}0:${THREAD}:603`, "ID の前方一致だけの別人");
    injectEvent(`discord:${ALICE}:consult-wrap`, "Alice のまとめ依頼");
    injectEvent(`discord:${BOB}:${THREAD}:602`, "Bob の指示");
    conversationInput("601", ALICE, "Alice の入力");
    const now = 1;
    db.prepare(`INSERT INTO staff_members (platform, platform_user_id, first_seen_at, last_seen_at, updated_at) VALUES ('discord', ?, ?, ?, ?)`)
      .run(ALICE, now, now, now);
    db.prepare(`INSERT INTO participants (platform, platform_user_id, display_name, canonical_name, first_seen_at, last_seen_at) VALUES ('discord', ?, 'Alice', 'alice', 1, 1)`)
      .run(ALICE);
    db.prepare(`INSERT INTO requester_profiles (id, platform, platform_user_id, created_at, updated_at) VALUES ('rp1', 'discord', ?, 1, 1)`)
      .run(ALICE);
    db.prepare(
      `INSERT INTO consultation_intakes (id, department_id, platform, platform_user_id, source, topic, skill_level, role_title, created_at)
       VALUES ('ci1', 'd1', 'discord', ?, 'forum', '相談の題', '初級', 'デザイナー', 1)`,
    ).run(ALICE);
    db.prepare(`INSERT INTO personal_budget_people (id, subsidiary_id, platform, platform_user_id, created_at, updated_at) VALUES ('pb1', 'glab', 'discord', ?, 1, 1)`).run(ALICE);
    db.prepare(`INSERT INTO personal_budget_monthly_usage (person_id, period, used_tokens, updated_at) VALUES ('pb1', '2026-12', 10, 1)`).run();
    db.prepare(`INSERT INTO bounty_reporters (id, platform, platform_user_id, created_at, updated_at) VALUES ('br1', 'discord', ?, 1, 1)`).run(ALICE);
    db.prepare(
      `INSERT INTO bounty_reports (id, reporter_kind, reporter_id, what_happened, intake_platform, intake_key, status, received_at, updated_at)
       VALUES ('b1', 'person', 'br1', '落ちる', 'discord', 'k1', 'received', 1, 1)`,
    ).run();
    db.prepare(
      `INSERT INTO subsidiary_requests (id, subsidiary_id, platform, platform_user_id, user_label, instruction, decision, created_at)
       VALUES ('sr1', 'glab', 'discord', ?, 'Alice', '依頼文', 'allow', 1)`,
    ).run(ALICE);
    db.prepare(
      `INSERT INTO private_consultations (id, department_id, requester_user_id, status, intake_json, created_at, updated_at)
       VALUES ('pc1', 'd1', ?, 'closed', '{"topic":"相談"}', 1, 1)`,
    ).run(ALICE);
    db.prepare(`INSERT INTO hideouts (id, guild_id, requester_id, status, viewers_json) VALUES ('h1', 'g', ?, 'closed', '[]')`).run(ALICE);
    db.prepare(`INSERT INTO chat_message_reactions (message_id, discord_user_id, kind, ts) VALUES (1, ?, 'like', 1)`).run(ALICE);
    // チームの行は本題でないので、 外部キーを外して議論の発言だけを置く。
    db.pragma("foreign_keys = OFF");
    db.prepare(
      `INSERT INTO team_discussion_messages (team_id, channel_id, message_id, author_id, content, revision) VALUES ('t1', 'c', 'm', ?, '議論', 1)`,
    ).run(ALICE);
  });

  it("exports everything stored about one person and nothing about others", () => {
    const exported = repo.exportPerson("discord", ALICE, Date.UTC(2026, 11, 6));
    expect(exported.exported_at).toBe("2026-12-06T00:00:00.000Z");
    const stores = exported.stores;
    expect(stores.chat_messages.map((row) => row.text)).toEqual(["Alice の発言"]);
    expect(stores.session_messages.map((row) => row.content)).toEqual(["Alice の指示"]);
    expect(stores.session_events).toHaveLength(1);
    expect(stores.conversation_inputs.map((row) => row.text)).toEqual(["Alice の入力"]);
    for (const store of ["staff_members", "participants", "requester_profiles", "consultation_intakes", "personal_budget_people",
      "bounty_reporters", "subsidiary_requests", "private_consultations", "hideouts", "chat_message_reactions", "team_discussion_messages"] as const) {
      expect(stores[store], store).toHaveLength(1);
    }
  });

  it("erases the person's bodies and rows about them, leaving other people untouched", () => {
    const counts = repo.erasePerson("discord", ALICE, 9);
    expect(counts).toMatchObject({
      chat_messages: 1, session_messages: 1, session_events: 1, conversation_inputs: 1,
      staff_members: 1, participants: 1, requester_profiles: 1, consultation_intakes: 1,
      personal_budget_people: 1, bounty_reporters: 1, subsidiary_requests: 1, private_consultations: 1, hideouts: 1,
      chat_message_reactions: 1, team_discussion_messages: 1,
    });
    // 本文に加えて platform の ID も落とすので、 その人の行はもう引けない。
    const after = repo.exportPerson("discord", ALICE);
    expect(Object.values(after.stores).every((rows) => rows.length === 0)).toBe(true);
    const erasedChat = one<{ text: string; author_label: string; metadata: string }>(`SELECT text, author_label, metadata FROM chat_messages WHERE id = 1`);
    expect(erasedChat.text).toBe("");
    expect(erasedChat.author_label).toBe("");
    expect(JSON.parse(erasedChat.metadata)).toEqual({ redacted: "person_erased", redacted_at: 9 });
    const erasedMessage = one<{ content: string; metadata: string }>(`SELECT content, metadata FROM session_messages WHERE id = 1`);
    expect(erasedMessage.content).toBe("");
    expect(erasedMessage.metadata).not.toContain(ALICE);
    const input = one<{ author_id: string; platform_message_id: string; text: string | null }>(`SELECT author_id, platform_message_id, text FROM conversation_inputs`);
    expect(input).toEqual({ author_id: "redacted", platform_message_id: expect.stringMatching(/^redacted:/), text: null });
    expect(one<{ what_happened: string; reporter_id: string | null }>(`SELECT what_happened, reporter_id FROM bounty_reports`))
      .toEqual({ what_happened: "", reporter_id: null });
    expect(one<{ c: number }>(`SELECT COUNT(*) c FROM personal_budget_monthly_usage`).c).toBe(0);
    const audit = one<{ kind: string; counts_json: string }>(`SELECT kind, counts_json FROM privacy_erasure_log`);
    expect(audit.kind).toBe("person_erase");
    expect(audit.counts_json).not.toContain(ALICE);
    expect(one<{ c: number }>(`SELECT COUNT(*) c FROM chat_messages WHERE text = 'Bob の発言'`).c).toBe(1);
    expect(one<{ c: number }>(`SELECT COUNT(*) c FROM session_messages WHERE content = 'ID の前方一致だけの別人'`).c).toBe(1);
    const events = (db.prepare(`SELECT payload FROM session_events ORDER BY id`).all() as Array<{ payload: string }>)
      .map((row) => JSON.parse(row.payload) as Record<string, unknown>);
    expect(events[0]).toMatchObject({ text: "", source: "redacted", redacted: "person_erased" });
    expect(events[1]).toMatchObject({ text: "Bob の指示" });
  });
});

describe("PersonalDataRepo.erasePerson rerun and github", () => {
  it("keeps the first redaction time when erased again", () => {
    chat({ text: "x", meta: { discord_user_id: ALICE, discord_message_id: "1", redacted: "retention_expired", redacted_at: 3 } });
    repo.erasePerson("discord", ALICE, 9);
    expect(JSON.parse(one<{ metadata: string }>(`SELECT metadata FROM chat_messages`).metadata))
      .toEqual({ redacted: "retention_expired", redacted_at: 3 });
    expect(repo.erasePerson("discord", ALICE, 20).chat_messages).toBe(0);
  });

  it("erases a GitHub login from the issue actor roster only", () => {
    db.prepare(
      `INSERT INTO github_actors (login, display_login, last_kind, last_repo, last_issue_number, first_seen_at, last_seen_at)
       VALUES ('some-user', 'some-user', 'author', 'org/repo', 1, 1, 1)`,
    ).run();
    expect(repo.exportPerson("github", "some-user").stores.github_actors).toHaveLength(1);
    expect(repo.erasePerson("github", "some-user").github_actors).toBe(1);
    expect(one<{ c: number }>(`SELECT COUNT(*) c FROM github_actors`).c).toBe(0);
  });
});
