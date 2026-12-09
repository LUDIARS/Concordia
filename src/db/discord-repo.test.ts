import { describe, it, expect, beforeEach } from "vitest";
import { makeTestDb, testDbPort, testDiscordConfig } from "../../tests/helpers/db.js";
import {
  classifyEmoji,
  makeChatMessageReactionsRepo,
  makeDiscordMessageMapRepo,
  makeDiscordPendingQuestionsRepo,
  makeDiscordSessionChannelsRepo,
} from "./discord-repo.js";

describe("classifyEmoji", () => {
  it("fine / bad / raw に分類", async () => {
    expect(classifyEmoji("👍")).toBe("fine");
    expect(classifyEmoji("✅")).toBe("fine");
    expect(classifyEmoji("👎")).toBe("bad");
    expect(classifyEmoji("❌")).toBe("bad");
    expect(classifyEmoji("🤔")).toBe("raw:🤔");
  });
});

describe("discord_config repo", () => {
  it("set/get/all", async () => {
    const db = makeTestDb();
    const repo = await testDiscordConfig(db);
    await repo.set("guild_id", "g1");
    await repo.set("guild_id", "g2"); // upsert
    expect(repo.get("guild_id")).toBe("g2");
    expect(repo.all()).toEqual({ guild_id: "g2" });
    expect(repo.get("missing")).toBeNull();
  });
});

describe("discord_session_channels repo", () => {
  let db: ReturnType<typeof makeTestDb>;
  beforeEach(() => { db = makeTestDb(); });

  it("upsert + find by session/channel + setStatus", async () => {
    const repo = makeDiscordSessionChannelsRepo(testDbPort(db));
    await repo.upsert({ session_id: "s1", channel_id: "c1", surface_message_id: "m1" });
    expect((await repo.findBySessionId("s1"))?.channel_id).toBe("c1");
    expect((await repo.findBySessionId("s1"))?.surface_message_id).toBe("m1");
    expect((await repo.findByChannelId("c1"))?.session_id).toBe("s1");
    await repo.setStatus("s1", "lost");
    expect((await repo.findBySessionId("s1"))?.status).toBe("lost");
  });

  it("upsert does not replace the first channel for a session", async () => {
    const repo = makeDiscordSessionChannelsRepo(testDbPort(db));
    await repo.upsert({ session_id: "s1", channel_id: "c1" });
    await repo.upsert({ session_id: "s1", channel_id: "c2", status: "lost" });

    expect((await repo.findBySessionId("s1"))?.channel_id).toBe("c1");
    expect((await repo.findByChannelId("c1"))?.session_id).toBe("s1");
    expect(await repo.findByChannelId("c2")).toBeNull();
    expect((await repo.findBySessionId("s1"))?.status).toBe("lost");
  });

  it("tryClaimRename は cooldown 内で false / 外で true", async () => {
    const repo = makeDiscordSessionChannelsRepo(testDbPort(db));
    await repo.upsert({ session_id: "s1", channel_id: "c1" });
    const t0 = 1_000_000;
    expect(await repo.tryClaimRename("s1", 300, t0)).toBe(true);
    // 直後の再 claim は cooldown 内
    expect(await repo.tryClaimRename("s1", 300, t0 + 100)).toBe(false);
    // cooldown 経過後は OK
    expect(await repo.tryClaimRename("s1", 300, t0 + 301)).toBe(true);
  });

  it("setWebhook で webhook を後追い保存", async () => {
    const repo = makeDiscordSessionChannelsRepo(testDbPort(db));
    await repo.upsert({ session_id: "s1", channel_id: "c1" });
    await repo.setWebhook("s1", "wh1", "tk1");
    const row = await repo.findBySessionId("s1");
    expect(row?.webhook_id).toBe("wh1");
    expect(row?.webhook_token).toBe("tk1");
  });

  it("sessions 行のない active channel だけを scope 内で orphan として返す", async () => {
    const repo = makeDiscordSessionChannelsRepo(testDbPort(db));
    await repo.upsert({ session_id: "orphan", channel_id: "c-orphan" });
    await repo.upsert({ session_id: "ended", channel_id: "c-ended", status: "ended" });
    db.prepare(`INSERT INTO sessions(id, provider, repo_path, host, started_at, status, last_seen_at) VALUES (?, ?, ?, ?, ?, ?, ?)`)
      .run("live", "codex", "repo", "host", 1, "active", 1);
    await repo.upsert({ session_id: "live", channel_id: "c-live" });

    expect((await repo.findOrphanedSessionChannels()).map((row) => row.session_id)).toEqual(["orphan"]);
  });
});

describe("discord_message_map repo", () => {
  it("put + findChatId", async () => {
    const db = makeTestDb();
    const repo = makeDiscordMessageMapRepo(testDbPort(db));
    await repo.put("dm1", 42);
    expect(await repo.findChatId("dm1")).toBe(42);
    await repo.put("dm1", 43); // upsert
    expect(await repo.findChatId("dm1")).toBe(43);
    expect(await repo.findChatId("nope")).toBeNull();
  });
});

describe("chat_message_reactions repo", () => {
  it("add / remove / countByMessage", async () => {
    const db = makeTestDb();
    const repo = makeChatMessageReactionsRepo(testDbPort(db));
    await repo.add({ message_id: 1, discord_user_id: "u1", kind: "fine" });
    await repo.add({ message_id: 1, discord_user_id: "u2", kind: "fine" });
    await repo.add({ message_id: 1, discord_user_id: "u1", kind: "fine" }); // 重複は NO-OP
    await repo.add({ message_id: 1, discord_user_id: "u3", kind: "bad" });
    await repo.add({ message_id: 1, discord_user_id: "u4", kind: "raw:🤔" });

    expect(await repo.countByMessage(1)).toEqual({ fine: 2, bad: 1, other: 1 });

    await repo.remove({ message_id: 1, discord_user_id: "u1", kind: "fine" });
    expect(await repo.countByMessage(1)).toEqual({ fine: 1, bad: 1, other: 1 });
  });
});

describe("discord_pending_questions repo", () => {
  it("insert / find / markAnswered / findLatestUnanswered", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q1 = await repo.insert({
      session_id: "s1",
      question: "Which option?",
      options: ["A", "B"],
    });
    expect(q1.id).toBeGreaterThan(0);
    expect((await repo.findLatestUnanswered("s1"))?.id).toBe(q1.id);
    await repo.setDiscordMessageId(q1.id, "m-1");
    expect((await repo.findById(q1.id))?.discord_message_id).toBe("m-1");
    await repo.markAnswered(q1.id, 1, "B");
    const after = await repo.findById(q1.id);
    expect(after?.answer_index).toBe(1);
    expect(after?.answer_text).toBe("B");
    expect(after?.answered_at).not.toBeNull();
    expect(await repo.findLatestUnanswered("s1")).toBeNull();
  });

  // 委託子の質問は一次受けを親にする (問題ログ 2026-09-05)。人間へ配信済みかどうかを
  // 行に残さないと、エスカレーションの二重配信と自動エスカレーションの判定ができない。
  it("parentSessionId を刻み、markEscalated は 1 度だけ true を返す", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({
      session_id: "child",
      question: "Q",
      options: ["A"],
      parentSessionId: "parent",
    });
    expect((await repo.findById(q.id))?.parent_session_id).toBe("parent");
    expect((await repo.findById(q.id))?.escalated_at).toBeNull();
    expect(await repo.markEscalated(q.id)).toBe(true);
    expect((await repo.findById(q.id))?.escalated_at).not.toBeNull();
    // 明示エスカレーションと自動エスカレーションが競合してもカードは 1 枚。
    expect(await repo.markEscalated(q.id)).toBe(false);
  });

  it("回答済みの質問はエスカレーションしない", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({ session_id: "child", question: "Q", options: ["A"], parentSessionId: "parent" });
    await repo.markAnswered(q.id, 0, "A");
    expect(await repo.markEscalated(q.id)).toBe(false);
  });

  it("閉鎖済みの質問は回答・ローカル解決・エスカレーションを受け付けない", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({ session_id: "child", question: "Q", options: ["A"], parentSessionId: "parent" });
    db.prepare("UPDATE discord_pending_questions SET closed_at = 100, close_reason = 'session_inactive' WHERE id = ?")
      .run(q.id);

    await expect(repo.markAnswered(q.id, 0, "A")).rejects.toThrow("question_closed_or_missing");
    await expect(repo.markAnsweredMulti(q.id, [0], "A")).rejects.toThrow("question_closed_or_missing");
    await expect(repo.markAnsweredOther(q.id, "other")).rejects.toThrow("question_closed_or_missing");
    expect(await repo.markEscalated(q.id)).toBe(false);
    await repo.markResolvedLocally(q.id);

    expect(await repo.findById(q.id)).toMatchObject({
      answered_at: null,
      answer_index: null,
      answer_text: null,
      escalated_at: null,
      closed_at: 100,
    });
    expect(await repo.listStaleParentRelayed(Number.MAX_SAFE_INTEGER, 10)).toEqual([]);
  });

  it("listStaleParentRelayed は親預かりで未回答・未エスカレーションの古い順だけ返す", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const stale = await repo.insert({ session_id: "child", question: "stale", options: ["A"], parentSessionId: "parent" });
    const answered = await repo.insert({ session_id: "child", question: "answered", options: ["A"], parentSessionId: "parent" });
    const escalated = await repo.insert({ session_id: "child", question: "escalated", options: ["A"], parentSessionId: "parent" });
    // 親がいない質問 (通常セッション) は最初から人間へ出ているので対象外。
    const noParent = await repo.insert({ session_id: "solo", question: "noParent", options: ["A"] });
    await repo.markAnswered(answered.id, 0, "A");
    await repo.markEscalated(escalated.id);

    const future = Math.floor(Date.now() / 1000) + 60;
    const rows = await repo.listStaleParentRelayed(future, 10);
    expect(rows.map((r) => r.id)).toEqual([stale.id]);
    expect(rows.map((r) => r.id)).not.toContain(noParent.id);

    // 猶予内 (作成時刻より前を指定) なら 1 件も引かない。
    expect(await repo.listStaleParentRelayed(0, 10)).toEqual([]);
  });

  it("markResolvedLocally は answered_at を立て answer_index は null、再回答を弾く準備", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({ session_id: "s1", question: "Q", options: ["A", "B"] });
    await repo.markResolvedLocally(q.id);
    const after = await repo.findById(q.id);
    expect(after?.answered_at).not.toBeNull();
    expect(after?.answer_index).toBeNull();
    expect(after?.answer_text).toBe("(resolved locally)");
    expect(await repo.findLatestUnanswered("s1")).toBeNull();
  });

  it("markResolvedLocally は既回答を上書きしない (idempotent)", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({ session_id: "s1", question: "Q", options: ["A", "B"] });
    await repo.markAnswered(q.id, 0, "A");
    await repo.markResolvedLocally(q.id); // WHERE answered_at IS NULL なので no-op
    const after = await repo.findById(q.id);
    expect(after?.answer_index).toBe(0);
    expect(after?.answer_text).toBe("A");
  });

  it("listAnsweredBySession は回答済みだけを新しい順に返す (フェーズ文脈索引用)", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q1 = await repo.insert({ session_id: "s1", question: "Q1", options: ["A"] });
    const q2 = await repo.insert({ session_id: "s1", question: "Q2", options: ["A"] });
    const unanswered = await repo.insert({ session_id: "s1", question: "Q3", options: ["A"] });
    const otherSession = await repo.insert({ session_id: "s2", question: "Q4", options: ["A"] });
    await repo.markAnswered(q1.id, 0, "A1");
    await repo.markAnswered(q2.id, 0, "A2");
    await repo.markAnswered(otherSession.id, 0, "A4");

    const rows = await repo.listAnsweredBySession("s1");
    // answered_at 同秒でも id DESC で後発 (Q2) が先頭に来る。未回答・別 session は含まない。
    expect(rows.map((row) => row.question)).toEqual(["Q2", "Q1"]);
    expect(rows.map((row) => row.answer_text)).toEqual(["A2", "A1"]);
    expect(rows.some((row) => row.id === unanswered.id)).toBe(false);
    expect((await repo.listAnsweredBySession("s1", 1)).map((row) => row.question)).toEqual(["Q2"]);
  });

  it("findUnansweredByQuestion は同一文の未回答だけ返す (冪等化用)", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({ session_id: "s1", question: "進めますか?", options: ["はい", "いいえ"] });
    // 同じ文 → 既存 id を返す (重複投稿防止)
    expect((await repo.findUnansweredByQuestion("s1", "進めますか?"))?.id).toBe(q.id);
    // 別 session / 別文 → null
    expect(await repo.findUnansweredByQuestion("s2", "進めますか?")).toBeNull();
    expect(await repo.findUnansweredByQuestion("s1", "別の質問")).toBeNull();
    // 回答済みになったら dedup 対象外 (= 次の同一質問は新規作成される)
    await repo.markAnswered(q.id, 0, "はい");
    expect(await repo.findUnansweredByQuestion("s1", "進めますか?")).toBeNull();
  });

  it("insert multiSelect + markAnsweredMulti / markAnsweredOther", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({
      session_id: "s1",
      question: "どれ?",
      options: ["A", "B", "C"],
      multiSelect: true,
    });
    expect((await repo.findById(q.id))?.multi_select).toBe(1);

    // 複数選択回答: answer_index は先頭、answer_indices_json に全 index、answer_text は結合。
    await repo.markAnsweredMulti(q.id, [0, 2], "A, C");
    const m = (await repo.findById(q.id))!;
    expect(m.answered_at).not.toBeNull();
    expect(m.answer_index).toBe(0);
    expect(JSON.parse(m.answer_indices_json!)).toEqual([0, 2]);
    expect(m.answer_text).toBe("A, C");

    // 自由文 (Other) 回答: answer_index は null、answer_text は本文。
    const q2 = await repo.insert({ session_id: "s1", question: "自由?", options: ["X"] });
    await repo.markAnsweredOther(q2.id, "勝手な文章");
    const o = (await repo.findById(q2.id))!;
    expect(o.answered_at).not.toBeNull();
    expect(o.answer_index).toBeNull();
    expect(o.answer_text).toBe("勝手な文章");
    expect(o.multi_select).toBe(0);
  });

  it("findRecentlyAnsweredByQuestion は回答後の遅延再 POST を窓内で拾う", async () => {
    const db = makeTestDb();
    const repo = makeDiscordPendingQuestionsRepo(testDbPort(db));
    const q = await repo.insert({ session_id: "s1", question: "進めますか?", options: ["はい", "いいえ"] });
    // 未回答のうちは null (= こちらは findUnansweredByQuestion が担当)
    expect(await repo.findRecentlyAnsweredByQuestion("s1", "進めますか?", 0)).toBeNull();
    await repo.markAnswered(q.id, 0, "はい");
    const answeredAt = (await repo.findById(q.id))!.answered_at!;
    // 窓内 (sinceTs <= answered_at) なら既存 id を返す → transcript-tail の遅延再 POST を弾く
    expect((await repo.findRecentlyAnsweredByQuestion("s1", "進めますか?", answeredAt))?.id).toBe(q.id);
    expect((await repo.findRecentlyAnsweredByQuestion("s1", "進めますか?", answeredAt - 600))?.id).toBe(q.id);
    // 窓外 (sinceTs > answered_at) なら拾わない
    expect(await repo.findRecentlyAnsweredByQuestion("s1", "進めますか?", answeredAt + 1)).toBeNull();
    // 別 session / 別文 → null
    expect(await repo.findRecentlyAnsweredByQuestion("s2", "進めますか?", 0)).toBeNull();
    expect(await repo.findRecentlyAnsweredByQuestion("s1", "別の質問", 0)).toBeNull();
  });
});

describe("patrol chat support (spec/feature/patrol-chat.md §7–§8)", () => {
  it("counts reacting users, not reaction kinds, and reflects removals", async () => {
    const db = makeTestDb();
    const repo = makeChatMessageReactionsRepo(testDbPort(db));
    await repo.add({ message_id: 1, discord_user_id: "u1", kind: "fine" });
    await repo.add({ message_id: 1, discord_user_id: "u1", kind: "raw:🔥" });
    await repo.add({ message_id: 1, discord_user_id: "u2", kind: "bad" });
    expect(await repo.reactorsByMessage(1)).toEqual({ distinct: 2, fine: 1, bad: 1 });
    await repo.remove({ message_id: 1, discord_user_id: "u2", kind: "bad" });
    expect(await repo.reactorsByMessage(1)).toEqual({ distinct: 1, fine: 1, bad: 0 });
  });

  it("finds the Discord message for a chat message only after delivery was recorded", async () => {
    const db = makeTestDb();
    const repo = makeDiscordMessageMapRepo(testDbPort(db));
    expect(await repo.findDiscordId(5)).toBeNull();
    await repo.put("d-1", 5);
    expect(await repo.findDiscordId(5)).toBe("d-1");
  });
});
