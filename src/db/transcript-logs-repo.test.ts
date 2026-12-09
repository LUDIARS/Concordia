import { describe, it, expect, beforeEach, afterEach } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { TAIL_MAX_SESSIONS, TAIL_SCAN_ROWS, TranscriptLogsRepo } from "./transcript-logs-repo.js";

let db: ReturnType<typeof makeTestDb>;
let repo: TranscriptLogsRepo;

beforeEach(() => {
  db = makeTestDb();
  repo = new TranscriptLogsRepo(testDbPort(db));
});

afterEach(async () => {
  // DB close (registerCleanup 側) より先に、保留中の setImmediate flush を
  // 止めてハンドル参照を手放す。 呼ばないと閉じた DB へ flush が飛んで落ちる。
  await repo.close();
});

function add(session_id: string, seq: number, kind = "text") {
  repo.insert({ session_id, seq, ts: seq, kind, payload: { text: `f${seq}` } });
}

describe("TranscriptLogsRepo.listFramesContaining time index", () => {
  it("keeps inclusive cutoff, cross-session ordering, limits and buffered frames", async () => {
    for (const [session_id, seq, ts, text] of [
      ["old", 0, 9, "ESCALATION old"],
      ["b", 4, 10, "ESCALATION later-sequence"],
      ["a", 2, 10, "ESCALATION first"],
      ["c", 1, 11, "ordinary frame"],
      ["d", 1, 12, "ESCALATION newest"],
    ] as const) repo.insert({ session_id, seq, ts, kind: "text", payload: { text } });
    const rows = await repo.listFramesContaining("ESCALATION", { sinceTs: 10, limit: 2 });
    expect(rows.map(row => [row.session_id, row.ts, row.seq])).toEqual([["a", 10, 2], ["b", 10, 4]]);
    expect(await repo.listFramesContaining("ESCALATION", { sinceTs: 10, limit: 10 })).toHaveLength(3);
    expect(await repo.listFramesContaining("ESCALATION", { limit: 10 })).toHaveLength(4);
  });

  it("uses the time range index without a temporary sort for the intake query", () => {
    const plans = db.prepare(`EXPLAIN QUERY PLAN
      SELECT id, session_id, seq, ts, kind, payload FROM transcript_logs
      WHERE payload LIKE ? AND ts >= ? ORDER BY ts ASC, seq ASC LIMIT ?
    `).all("%ESCALATION%", 10, 1000) as Array<{ detail: string }>;
    const detail = plans.map(row => row.detail).join("\n");
    expect(detail).toContain("SEARCH transcript_logs USING INDEX idx_transcript_logs_ts_seq");
    expect(detail).not.toContain("USE TEMP B-TREE");
  });
});

describe("TranscriptLogsRepo.maxId", () => {
  it("frame が無ければ 0 を返す", async () => {
    expect(await repo.maxId("s1")).toBe(0);
  });

  it("セッションの最大 row id を返す (別セッションは混ざらない)", async () => {
    add("s1", 1);
    add("s1", 2);
    add("s2", 1);
    const max1 = await repo.maxId("s1");
    // s1 の 2 frame のうち後勝ちの id が返る。 s2 の行には影響されない。
    expect(max1).toBeGreaterThan(0);
    expect(await repo.listBySession("s1", { since_id: max1 })).toHaveLength(0);
    expect(await repo.listBySession("s1", { since_id: max1 - 1 })).toHaveLength(1);
  });
});

describe("TranscriptLogsRepo.listBySession tail", () => {
  it("returns the latest limited frames in chronological order", async () => {
    for (let i = 1; i <= 5; i += 1) add("s1", i);
    add("s2", 100);

    expect((await repo.listBySession("s1", { limit: 2, tail: true })).map((r) => r.seq)).toEqual([4, 5]);
  });

  it("treats since_id as incremental even when tail is also requested", async () => {
    for (let i = 1; i <= 5; i += 1) add("s1", i);
    const firstTwo = await repo.listBySession("s1", { limit: 2 });
    const sinceId = firstTwo[firstTwo.length - 1].id;

    expect((await repo.listBySession("s1", { since_id: sinceId, limit: 2, tail: true })).map((r) => r.seq)).toEqual([3, 4]);
  });
});

describe("TranscriptLogsRepo.insert idempotency", () => {
  it("新規 frame は true / 行が 1 行だけ増える", async () => {
    expect(repo.insert({ session_id: "s1", seq: 0, ts: 1, kind: "raw", payload: { a: 1 } })).toBe(true);
    expect(await repo.countBySession("s1")).toBe(1);
  });

  it("同 (session_id, seq) の再送 (at-least-once) は冪等成功として true を返す", async () => {
    // Lictor sink は timeout 後に同 seq で再送する。 1 回目が実は届いていた場合の
    // 重複 POST を false で返すと requirePersisted な書き手が死ぬ (2026-07-12 実障害)。
    repo.insert({ session_id: "s1", seq: 0, ts: 1, kind: "raw", payload: { a: 1 } });
    expect(repo.insert({ session_id: "s1", seq: 0, ts: 2, kind: "raw", payload: { a: 1 } })).toBe(true);
    // 行は増えず、 先勝ちの内容が保持される。
    expect(await repo.countBySession("s1")).toBe(1);
    expect((await repo.listBySession("s1"))[0].ts).toBe(1);
  });

  it("別セッションの同 seq は独立に挿入される", async () => {
    expect(repo.insert({ session_id: "s1", seq: 0, ts: 1, kind: "raw", payload: null })).toBe(true);
    expect(repo.insert({ session_id: "s2", seq: 0, ts: 1, kind: "raw", payload: null })).toBe(true);
    expect(await repo.countBySession("s1")).toBe(1);
    expect(await repo.countBySession("s2")).toBe(1);
  });
});

describe("TranscriptLogsRepo async flush", () => {
  it("insert はキュー投入のみで同期的に DB へ書かない (即時 countBySession は 0)", () => {
    // insert() が同期 db.prepare().run() を直接呼ばず setImmediate に委譲していることの
    // 回帰検知。 flush を経由しない生カウントで確認する。
    repo.insert({ session_id: "s1", seq: 0, ts: 1, kind: "raw", payload: null });
    const rawCount = (db.prepare(`SELECT COUNT(*) AS n FROM transcript_logs`).get() as { n: number }).n;
    expect(rawCount).toBe(0);
  });

  it("flush 後は queued frame が DB に反映される", async () => {
    repo.insert({ session_id: "s1", seq: 0, ts: 1, kind: "raw", payload: { a: 1 } });
    repo.insert({ session_id: "s1", seq: 1, ts: 2, kind: "raw", payload: { a: 2 } });
    await repo.flush();
    expect(await repo.countBySession("s1")).toBe(2);
  });

  it("大量 insert (バッチサイズ超過) でも flush で全件反映される (順序逆転なし)", async () => {
    const total = 450; // FLUSH_BATCH_SIZE(200) をまたぐ件数
    for (let i = 0; i < total; i += 1) {
      repo.insert({ session_id: "s1", seq: i, ts: i, kind: "raw", payload: { i } });
    }
    await repo.flush();
    const entries = await repo.listBySession("s1", { limit: total });
    expect(entries).toHaveLength(total);
    expect(entries.map((e) => e.seq)).toEqual(Array.from({ length: total }, (_, i) => i));
    expect(entries.every((entry, index) => index === 0 || entry.id > entries[index - 1].id)).toBe(true);
  });

  it("setImmediate ごとに最大 200 件ずつ flush する", async () => {
    for (let i = 0; i < 450; i += 1) {
      repo.insert({ session_id: "s1", seq: i, ts: i, kind: "raw", payload: null });
    }
    const rawCount = (): number => (
      db.prepare(`SELECT COUNT(*) AS n FROM transcript_logs`).get() as { n: number }
    ).n;

    // 書き込みは口の transaction 経由で、 BEGIN が次の setImmediate 以降になる。
    // 何 tick かかるかではなく、 途中で見える件数が 200 件単位の区切りだけであることを確かめる。
    const seen: number[] = [];
    for (let turn = 0; turn < 100 && rawCount() < 450; turn += 1) {
      await new Promise((resolve) => setImmediate(resolve));
      const n = rawCount();
      if (seen[seen.length - 1] !== n) seen.push(n);
    }
    expect(seen.filter((n) => n > 0)).toEqual([200, 400, 450]);
  });

  it("listBySession / maxId / tsSpan / countBySession はいずれも未 flush の frame を読み逃さない", async () => {
    repo.insert({ session_id: "s1", seq: 0, ts: 10, kind: "raw", payload: null });
    expect(await repo.countBySession("s1")).toBe(1);
    expect(await repo.maxId("s1")).toBeGreaterThan(0);
    expect(await repo.tsSpan("s1")).toEqual({ first_ts: 10, last_ts: 10 });
    expect(await repo.listBySession("s1")).toHaveLength(1);
  });

  it("flush 失敗時は queued frame を保持し、次の flush で再試行できる", async () => {
    db.exec(`
      CREATE TRIGGER reject_transcript_insert
      BEFORE INSERT ON transcript_logs
      BEGIN
        SELECT RAISE(ABORT, 'temporary failure');
      END
    `);
    repo.insert({ session_id: "s1", seq: 0, ts: 1, kind: "raw", payload: null });
    await expect(repo.flush()).rejects.toThrow("temporary failure");

    db.exec(`DROP TRIGGER reject_transcript_insert`);
    await repo.flush();
    expect(await repo.countBySession("s1")).toBe(1);
  });

  it("JSON 化できない payload は非同期 callback へ持ち越さず insert で拒否する", () => {
    const payload: { self?: unknown } = {};
    payload.self = payload;
    expect(() => repo.insert({
      session_id: "s1",
      seq: 0,
      ts: 1,
      kind: "raw",
      payload,
    })).toThrow();
  });

  it("close は queued frame を書き切り、以後の insert を拒否する", async () => {
    repo.insert({ session_id: "s1", seq: 0, ts: 1, kind: "raw", payload: null });
    await repo.close();
    const rawCount = (db.prepare(`SELECT COUNT(*) AS n FROM transcript_logs`).get() as { n: number }).n;
    expect(rawCount).toBe(1);
    expect(() => repo.insert({
      session_id: "s1",
      seq: 1,
      ts: 2,
      kind: "raw",
      payload: null,
    })).toThrow("closed");
  });
});

describe("TranscriptLogsRepo.latestTailBySessions", () => {
  it("returns the latest assistant text and tool-use per session", async () => {
    repo.insert({ session_id: "s1", seq: 1, ts: 1, kind: "text", payload: { role: "assistant", text: "old" } });
    repo.insert({ session_id: "s1", seq: 2, ts: 2, kind: "tool-use", payload: { name: "Read" } });
    repo.insert({ session_id: "s1", seq: 3, ts: 3, kind: "text", payload: { role: "assistant", text: "new" } });
    repo.insert({ session_id: "s1", seq: 4, ts: 4, kind: "text", payload: { role: "user", text: "human" } });
    repo.insert({ session_id: "s2", seq: 1, ts: 5, kind: "tool-use", payload: { name: "Bash" } });

    const tails = await repo.latestTailBySessions(["s1", "s2", "s1", "missing"]);
    expect(tails.get("s1")).toEqual({
      lastText: { ts: 3, payload: { role: "assistant", text: "new" } },
      lastToolUse: { ts: 2, payload: { name: "Read" } },
    });
    expect(tails.get("s2")).toEqual({ lastText: null, lastToolUse: { ts: 5, payload: { name: "Bash" } } });
    expect(tails.get("missing")).toEqual({ lastText: null, lastToolUse: null });
  });

  it("only scans the recent tail of each session and caps the session count", async () => {
    repo.insert({ session_id: "s1", seq: 1, ts: 1, kind: "text", payload: { role: "assistant", text: "too old" } });
    for (let seq = 2; seq <= TAIL_SCAN_ROWS + 1; seq += 1) {
      repo.insert({ session_id: "s1", seq, ts: seq, kind: "thinking", payload: {} });
    }
    expect((await repo.latestTailBySessions(["s1"])).get("s1")?.lastText).toBeNull();

    const ids = Array.from({ length: TAIL_MAX_SESSIONS + 5 }, (_, index) => `x${index}`);
    expect((await repo.latestTailBySessions(ids)).size).toBe(TAIL_MAX_SESSIONS);
    expect((await repo.latestTailBySessions([])).size).toBe(0);
  });
});
