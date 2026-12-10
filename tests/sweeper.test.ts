import { afterEach, describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { SessionsRepo } from "../src/db/sessions-repo.js";
import { TasksRepo } from "../src/db/tasks-repo.js";
import { RulesRepo } from "../src/db/rules-repo.js";
import { StatsRepo } from "../src/db/stats-repo.js";
import { TranscriptLogsRepo } from "../src/db/transcript-logs-repo.js";
import { SessionMessagesRepo } from "../src/db/session-messages-repo.js";
import { isWithinLogPurgeWindow, startSweeper } from "../src/sweeper.js";
import { eventBus, type ConcordiaEvent } from "../src/events.js";

let cleanup: Array<() => void> = [];

afterEach(() => {
  for (const fn of cleanup.splice(0)) fn();
  vi.useRealTimers();
});

async function startSession(repo: SessionsRepo, id: string, lastSeenAt: number): Promise<void> {
  await repo.insertSession({
    id,
    provider: "claude-code",
    repo_path: "/workspace/project",
    repo_origin: "origin",
    branch: "main",
    host: "host",
    started_at: lastSeenAt,
    last_seen_at: lastSeenAt,
    transcript_path: null,
    metadata: null,
  });
}

describe("sweeper session.lost event", () => {
  it("emits lost once", async () => {
    vi.useFakeTimers();
    vi.setSystemTime(new Date("2026-07-05T00:00:30Z"));
    const now = Math.floor(Date.now() / 1000);
    const db = makeTestDb();
    const sessions = new SessionsRepo(testDbPort(db));
    const tasks = new TasksRepo(testDbPort(db));
    const transcriptLogs = new TranscriptLogsRepo(testDbPort(db));
    const sessionMessages = new SessionMessagesRepo(testDbPort(db));
    const rules = new RulesRepo(testDbPort(db));
    const stats = new StatsRepo(testDbPort(db));
    await startSession(sessions, "stale-one", now - 100);

    const events: ConcordiaEvent[] = [];
    cleanup.push(eventBus.subscribe((ev) => events.push(ev)));

    const sweeper = startSweeper({
      repo: sessions,
      tasks,
      transcriptLogs,
      sessionMessages,
      rules,
      stats,
      intervalMs: 60_000,
      lostAfterSec: 10,
      abandonedAfterSec: 3_600,
      lostPurgeAfterSec: 3_600,
      purgeAfterDays: 30,
      transcriptRetentionDays: 90,
      rulesLogRetentionDays: 90,
      sessionStatsRetentionDays: 90,
    });
    cleanup.push(sweeper.stop);

    await sweeper.runOnce();
    await sweeper.runOnce();

    expect(events.filter((ev) => ev.type === "session.lost").map((ev) => ev.session_id)).toEqual(["stale-one"]);
    expect((await sessions.findSession("stale-one"))?.status).toBe("lost");
  });

  it("marks an incomplete session-end lost after traffic and WS stop", async () => {
    vi.useFakeTimers();
    vi.setSystemTime(new Date("2026-07-05T00:00:30Z"));
    const now = Math.floor(Date.now() / 1000);
    const db = makeTestDb();
    const sessions = new SessionsRepo(testDbPort(db));
    const tasks = new TasksRepo(testDbPort(db));
    const transcriptLogs = new TranscriptLogsRepo(testDbPort(db));
    const sessionMessages = new SessionMessagesRepo(testDbPort(db));
    const rules = new RulesRepo(testDbPort(db));
    const stats = new StatsRepo(testDbPort(db));
    await startSession(sessions, "ending-stale", now - 100);
    await sessions.mergeMetadata("ending-stale", { session_end_pending_at: now - 100 });
    await sessions.setStatus("ending-stale", "ended", now - 100, now - 100);

    const events: ConcordiaEvent[] = [];
    cleanup.push(eventBus.subscribe((ev) => events.push(ev)));
    const sweeper = startSweeper({
      repo: sessions,
      tasks,
      transcriptLogs,
      sessionMessages,
      rules,
      stats,
      intervalMs: 60_000,
      lostAfterSec: 10,
      abandonedAfterSec: 3_600,
      lostPurgeAfterSec: 3_600,
      purgeAfterDays: 30,
      transcriptRetentionDays: 90,
      rulesLogRetentionDays: 90,
      sessionStatsRetentionDays: 90,
    });
    cleanup.push(sweeper.stop);

    await sweeper.runOnce();

    expect((await sessions.findSession("ending-stale"))?.status).toBe("lost");
    expect(events.filter((event) => event.type === "session.lost").map((event) => event.session_id)).toEqual(["ending-stale"]);
    expect((await sessions.allEvents("ending-stale")).at(-1)?.payload).toContain("session-end completion not received");
  });

  it("purges old transcript, rule log, and session stat rows in one pass", async () => {
    vi.useFakeTimers();
    vi.setSystemTime(new Date("2026-07-12T00:00:00Z"));
    const now = Math.floor(Date.now() / 1000);
    const oldTs = now - 91 * 86400;
    const recentTs = now - 89 * 86400;
    const db = makeTestDb();
    const sessions = new SessionsRepo(testDbPort(db));
    const tasks = new TasksRepo(testDbPort(db));
    const transcriptLogs = new TranscriptLogsRepo(testDbPort(db));
    const sessionMessages = new SessionMessagesRepo(testDbPort(db));
    const rules = new RulesRepo(testDbPort(db));
    const stats = new StatsRepo(testDbPort(db));

    transcriptLogs.insert({ session_id: "old", seq: 0, ts: oldTs, kind: "text", payload: {} });
    transcriptLogs.insert({ session_id: "recent", seq: 0, ts: recentTs, kind: "text", payload: {} });
    await sessionMessages.upsert({ session_id: "old", ts: oldTs, author_type: "user", author_label: "User", content: "old" });
    await sessionMessages.upsert({ session_id: "recent", ts: recentTs, author_type: "user", author_label: "User", content: "recent" });
    db.prepare(`INSERT INTO rules_log(ts, rule_id, action, actor) VALUES (?, NULL, 'fire', 'engine')`).run(oldTs);
    db.prepare(`INSERT INTO rules_log(ts, rule_id, action, actor) VALUES (?, NULL, 'fire', 'engine')`).run(recentTs);
    await stats.insert({ session_id: "old", ts: oldTs, payload: {} });
    await stats.insert({ session_id: "recent", ts: recentTs, payload: {} });

    const sweeper = startSweeper({
      repo: sessions,
      tasks,
      transcriptLogs,
      sessionMessages,
      rules,
      stats,
      intervalMs: 60_000,
      lostAfterSec: 1_800,
      abandonedAfterSec: 86_400,
      lostPurgeAfterSec: 1_800,
      purgeAfterDays: 90,
      transcriptRetentionDays: 90,
      rulesLogRetentionDays: 90,
      sessionStatsRetentionDays: 90,
      // ログ刈り込みは夜間窓限定 (isWithinLogPurgeWindow)。JST 02:00 を注入して窓内で検証する。
      nowDate: () => new Date("2026-07-11T17:00:00Z"),
    });
    cleanup.push(sweeper.stop);

    await sweeper.runOnce();

    expect(await transcriptLogs.countBySession("old")).toBe(0);
    expect(await transcriptLogs.countBySession("recent")).toBe(1);
    expect(await sessionMessages.list("old")).toHaveLength(0);
    expect(await sessionMessages.list("recent")).toHaveLength(1);
    expect(await rules.recentLogs()).toHaveLength(1);
    expect(await stats.history("old")).toHaveLength(0);
    expect(await stats.history("recent")).toHaveLength(1);
  });

  it("defers log purges outside the nightly window (daytime keeps rows)", async () => {
    vi.useFakeTimers();
    vi.setSystemTime(new Date("2026-07-12T00:00:00Z"));
    const now = Math.floor(Date.now() / 1000);
    const oldTs = now - 91 * 86400;
    const db = makeTestDb();
    const sessions = new SessionsRepo(testDbPort(db));
    const tasks = new TasksRepo(testDbPort(db));
    const transcriptLogs = new TranscriptLogsRepo(testDbPort(db));
    const sessionMessages = new SessionMessagesRepo(testDbPort(db));
    const rules = new RulesRepo(testDbPort(db));
    const stats = new StatsRepo(testDbPort(db));

    transcriptLogs.insert({ session_id: "old", seq: 0, ts: oldTs, kind: "text", payload: {} });

    const sweeper = startSweeper({
      repo: sessions,
      tasks,
      transcriptLogs,
      sessionMessages,
      rules,
      stats,
      intervalMs: 60_000,
      lostAfterSec: 1_800,
      abandonedAfterSec: 86_400,
      lostPurgeAfterSec: 1_800,
      purgeAfterDays: 90,
      transcriptRetentionDays: 90,
      rulesLogRetentionDays: 90,
      sessionStatsRetentionDays: 90,
      // 日中 (JST 14:00)。zip 同期 deflate + DELETE の event loop stall を避けるため刈らない。
      nowDate: () => new Date("2026-07-12T05:00:00Z"),
    });
    cleanup.push(sweeper.stop);

    await sweeper.runOnce();

    expect(await transcriptLogs.countBySession("old")).toBe(1);
  });

  it("passes whether the tick is inside the nightly window to the retention sweep and survives its failure", async () => {
    const db = makeTestDb();
    const runRetentionSweep = vi.fn(async (_input: { inNightWindow: boolean }) => { throw new Error("disk busy"); });
    let nowDate = new Date("2026-07-12T05:00:00Z"); // JST 14:00
    const sweeper = startSweeper({
      repo: new SessionsRepo(testDbPort(db)),
      tasks: new TasksRepo(testDbPort(db)),
      transcriptLogs: new TranscriptLogsRepo(testDbPort(db)),
      sessionMessages: new SessionMessagesRepo(testDbPort(db)),
      rules: new RulesRepo(testDbPort(db)),
      stats: new StatsRepo(testDbPort(db)),
      intervalMs: 60_000,
      lostAfterSec: 1_800,
      abandonedAfterSec: 86_400,
      lostPurgeAfterSec: 1_800,
      purgeAfterDays: 30,
      transcriptRetentionDays: 7,
      rulesLogRetentionDays: 7,
      sessionStatsRetentionDays: 7,
      nowDate: () => nowDate,
      runRetentionSweep,
    });
    cleanup.push(sweeper.stop);

    await expect(sweeper.runOnce()).resolves.toBeUndefined();
    expect(runRetentionSweep).toHaveBeenLastCalledWith({ inNightWindow: false });

    nowDate = new Date("2026-07-11T17:00:00Z"); // JST 02:00
    await expect(sweeper.runOnce()).resolves.toBeUndefined();
    expect(runRetentionSweep).toHaveBeenLastCalledWith({ inNightWindow: true });
    expect(runRetentionSweep).toHaveBeenCalledTimes(2);
  });

  it("isWithinLogPurgeWindow: 01:00-02:59 のみ true", () => {
    expect(isWithinLogPurgeWindow(new Date("2025-12-31T15:59:59Z"))).toBe(false); // JST 00:59:59
    expect(isWithinLogPurgeWindow(new Date("2025-12-31T16:00:00Z"))).toBe(true); // JST 01:00:00
    expect(isWithinLogPurgeWindow(new Date("2025-12-31T17:59:59Z"))).toBe(true); // JST 02:59:59
    expect(isWithinLogPurgeWindow(new Date("2025-12-31T18:00:00Z"))).toBe(false); // JST 03:00:00
    expect(isWithinLogPurgeWindow(new Date("2026-01-01T05:00:00Z"))).toBe(false); // JST 14:00:00
  });
});
