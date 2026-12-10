import { afterEach, describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { FakeKvs, fakeConcordiaKvs } from "./helpers/fake-kvs.js";
import { SessionsRepo } from "../src/db/sessions-repo.js";
import { TasksRepo } from "../src/db/tasks-repo.js";
import { RulesRepo } from "../src/db/rules-repo.js";
import { StatsRepo } from "../src/db/stats-repo.js";
import { TranscriptLogsRepo } from "../src/db/transcript-logs-repo.js";
import { SessionMessagesRepo } from "../src/db/session-messages-repo.js";
import { startSweeper } from "../src/sweeper.js";
import { NO_KVS } from "../src/kvs/concordia-kvs.js";
import { KvsSessionPresence, SESSION_PRESENCE_DB_INTERVAL_MS } from "../src/kvs/session-presence.js";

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

describe("セッションの presence (SPEC-CC-KVS-PRESENCE)", () => {
  it("KVS に毎回置き、 DB へはセッションごとに 60 秒に 1 回だけ書く (プロセスをまたいで)", async () => {
    const fake = new FakeKvs();
    const first = new KvsSessionPresence(fakeConcordiaKvs(fake));
    const second = new KvsSessionPresence(fakeConcordiaKvs(fake));
    expect(await first.beat("sess-1", 100)).toBe(true);
    expect(await second.beat("sess-1", 101)).toBe(false);
    expect(await first.lastSeen("sess-1")).toBe(101);
    fake.advance(SESSION_PRESENCE_DB_INTERVAL_MS);
    expect(await second.beat("sess-1", 161)).toBe(true);
    expect(fake.keysWithoutTtl()).toEqual([]);
  });

  it("KVS が落ちている・使わない・形の合わない id のときは毎回 DB に書く", async () => {
    const fake = new FakeKvs();
    const presence = new KvsSessionPresence(fakeConcordiaKvs(fake));
    fake.down = true;
    expect(await presence.beat("sess-1", 100)).toBe(true);
    expect(await presence.lastSeen("sess-1")).toBeNull();
    fake.down = false;
    expect(await presence.beat("123456789012345678", 100)).toBe(true);
    expect(await new KvsSessionPresence(NO_KVS).beat("sess-1", 100)).toBe(true);
    expect(await new KvsSessionPresence(NO_KVS).lastSeen("sess-1")).toBeNull();
  });

  it("SessionsRepo は門が書かないと言ったら last_seen_at を書かない", async () => {
    const db = makeTestDb();
    const fake = new FakeKvs();
    const repo = new SessionsRepo(testDbPort(db), new KvsSessionPresence(fakeConcordiaKvs(fake)));
    await startSession(repo, "sess-1", 50);
    await repo.updateHeartbeat("sess-1", 100);
    await repo.updateHeartbeat("sess-1", 110);
    expect((await repo.findSession("sess-1"))?.last_seen_at).toBe(100);
    await repo.writeLastSeen("sess-1", 120);
    expect((await repo.findSession("sess-1"))?.last_seen_at).toBe(120);
  });

  it("sweeper は KVS の presence が新しければ lost にせず DB を書き直し、 無ければ lost にする", async () => {
    vi.useFakeTimers();
    vi.setSystemTime(new Date("2026-07-05T00:00:30Z"));
    const now = Math.floor(Date.now() / 1000);
    const db = makeTestDb();
    const fake = new FakeKvs();
    const presence = new KvsSessionPresence(fakeConcordiaKvs(fake));
    const sessions = new SessionsRepo(testDbPort(db), presence);
    await startSession(sessions, "alive-in-kvs", now - 100);
    await startSession(sessions, "gone", now - 100);
    // DB への書き込みは間引かれ、 KVS にだけ新しい時刻がある。
    await presence.beat("alive-in-kvs", now - 200);
    await presence.beat("alive-in-kvs", now - 2);

    const sweeper = startSweeper({
      repo: sessions,
      tasks: new TasksRepo(testDbPort(db)),
      transcriptLogs: new TranscriptLogsRepo(testDbPort(db)),
      sessionMessages: new SessionMessagesRepo(testDbPort(db)),
      rules: new RulesRepo(testDbPort(db)),
      stats: new StatsRepo(testDbPort(db)),
      presence,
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

    const alive = await sessions.findSession("alive-in-kvs");
    expect(alive?.status).toBe("active");
    expect(alive?.last_seen_at).toBe(now - 2);
    expect((await sessions.findSession("gone"))?.status).toBe("lost");
  });
});
