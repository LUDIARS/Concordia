import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SlackSessionArchiveLifecycle } from "./session-channel-archive.js";
import { makeSlackSessionChannelsRepo } from "./session-channels-repo.js";

describe("SlackSessionArchiveLifecycle", () => {
  it("archives due channels and retries failures without marking them archived", async () => {
    let now = 100;
    const repo = makeSlackSessionChannelsRepo(testDbPort(makeTestDb()), () => now);
    await repo.upsert({ session_id: "ok", channel_id: "C1", channel_name: "ok" });
    await repo.upsert({ session_id: "retry", channel_id: "C2", channel_name: "retry" });
    await repo.scheduleArchive("ok", 100);
    await repo.scheduleArchive("retry", 100);
    const archive = vi.fn()
      .mockResolvedValueOnce({ ok: true })
      .mockRejectedValueOnce(new Error("temporary"))
      .mockResolvedValueOnce({ ok: true });
    const lifecycle = new SlackSessionArchiveLifecycle({
      repo,
      client: { conversations: { archive } },
      delaySeconds: 30,
      now: () => now,
    });

    await lifecycle.sweep();
    expect((await repo.findBySessionId("ok"))?.archived_at).toBe(100);
    expect((await repo.findBySessionId("retry"))?.archived_at).toBeNull();
    now = 101;
    await lifecycle.sweep();
    expect((await repo.findBySessionId("retry"))?.archived_at).toBe(101);
  });

  it("cancel() withdraws a pending archive so a resumed session is not archived on the next sweep", async () => {
    // セッション再開シナリオ: session.ended → schedule() で archive 予約が立つが、
    // archived_at が付く前に session.started (再開) が来たら cancel() で取り消す。
    // 取り消さなければ、 次の sweep で「今もアクティブな」 チャンネルが archive される
    // (継続レビュー指摘: slack/bot.ts:457)。
    const db = makeTestDb();
    const repo = makeSlackSessionChannelsRepo(testDbPort(db), () => 100);
    // 再開したセッションは active。 行が無ければ sweep が取りこぼしとして予約し直す。
    db.prepare(`INSERT INTO sessions (id, provider, repo_path, repo_origin, branch, host, started_at, last_seen_at, status)
      VALUES ('s1', 'claude-code', 'D:/x', NULL, 'main', 'h', 1, 1, 'active')`).run();
    await repo.upsert({ session_id: "s1", channel_id: "C1", channel_name: "one" });
    await repo.scheduleArchive("s1", 100);
    const archive = vi.fn(async () => ({ ok: true }));
    const lifecycle = new SlackSessionArchiveLifecycle({
      repo,
      client: { conversations: { archive } },
      delaySeconds: 30,
      now: () => 100,
    });

    lifecycle.cancel("s1");
    await lifecycle.sweep();

    expect(archive).not.toHaveBeenCalled();
    expect(await repo.findBySessionId("s1")).toMatchObject({ archive_due_at: null, archived_at: null });
  });

  it("sweeps overdue rows on start and releases its single timer on stop", async () => {
    const repo = makeSlackSessionChannelsRepo(testDbPort(makeTestDb()), () => 100);
    await repo.upsert({ session_id: "s1", channel_id: "C1", channel_name: "one" });
    await repo.scheduleArchive("s1", 99);
    const archive = vi.fn(async () => ({ ok: true }));
    const setIntervalFn = vi.fn((_handler: () => void, _ms: number) => ({ unref: vi.fn() }) as never);
    const clearIntervalFn = vi.fn();
    const lifecycle = new SlackSessionArchiveLifecycle({
      repo,
      client: { conversations: { archive } },
      delaySeconds: 30,
      now: () => 100,
      setIntervalFn: setIntervalFn as never,
      clearIntervalFn: clearIntervalFn as never,
    });

    await lifecycle.start();
    await lifecycle.start();
    expect(archive).toHaveBeenCalledTimes(1);
    expect(setIntervalFn).toHaveBeenCalledTimes(1);
    await lifecycle.stop();
    expect(clearIntervalFn).toHaveBeenCalledTimes(1);
  });
  it("start() schedules channels whose session ended or vanished without session.ended", async () => {
    const db = makeTestDb();
    const repo = makeSlackSessionChannelsRepo(testDbPort(db), () => 100);
    const insert = (id: string, status: string) => db.prepare(
      `INSERT INTO sessions (id, provider, repo_path, repo_origin, branch, host, started_at, last_seen_at, status)
       VALUES (?, 'claude-code', 'D:/x', NULL, 'main', 'h', 1, 1, ?)`).run(id, status);
    insert("active", "active");
    insert("ended", "ended");
    for (const id of ["active", "ended", "missing", "done"]) await repo.upsert({ session_id: id, channel_id: `C-${id}`, channel_name: id });
    await repo.markArchived("done", 50);
    const archive = vi.fn(async (_args: { channel: string }) => ({ ok: true }));
    const lifecycle = new SlackSessionArchiveLifecycle({
      repo, client: { conversations: { archive } }, delaySeconds: 0, now: () => 100,
      setIntervalFn: (() => ({ unref() {} })) as unknown as typeof setInterval, clearIntervalFn: (() => {}) as unknown as typeof clearInterval,
    });
    await lifecycle.start();
    expect(archive.mock.calls.map(([args]) => args.channel).sort()).toEqual(["C-ended", "C-missing"]);
    expect((await repo.findBySessionId("active"))?.archive_due_at).toBeNull();
    expect((await repo.findBySessionId("done"))?.archived_at).toBe(50);
    await lifecycle.stop();
  });

  it("picks up a session that vanished after start on a later sweep", async () => {
    const db = makeTestDb();
    const repo = makeSlackSessionChannelsRepo(testDbPort(db), () => 100);
    db.prepare(`INSERT INTO sessions (id, provider, repo_path, repo_origin, branch, host, started_at, last_seen_at, status)
      VALUES ('purged', 'claude-code', 'D:/x', NULL, 'main', 'h', 1, 1, 'active')`).run();
    await repo.upsert({ session_id: "purged", channel_id: "C-purged", channel_name: "purged" });
    const archive = vi.fn(async (_args: { channel: string }) => ({ ok: true }));
    const lifecycle = new SlackSessionArchiveLifecycle({ repo, client: { conversations: { archive } }, delaySeconds: 0, now: () => 100 });

    await lifecycle.sweep();
    expect(archive).not.toHaveBeenCalled();
    // lost → abandoned → purge は session.ended を出さずに行を消す。
    db.prepare("DELETE FROM sessions WHERE id = 'purged'").run();
    await lifecycle.sweep();
    expect(archive).toHaveBeenCalledWith({ channel: "C-purged" });
    expect((await repo.findBySessionId("purged"))?.archived_at).toBe(100);
  });

  it("withdraws a pending archive when the session came back to active without session.started", async () => {
    const db = makeTestDb();
    const repo = makeSlackSessionChannelsRepo(testDbPort(db), () => 100);
    db.prepare(`INSERT INTO sessions (id, provider, repo_path, repo_origin, branch, host, started_at, last_seen_at, status)
      VALUES ('revived', 'claude-code', 'D:/x', NULL, 'main', 'h', 1, 1, 'active')`).run();
    await repo.upsert({ session_id: "revived", channel_id: "C-revived", channel_name: "revived" });
    await repo.scheduleArchive("revived", 90);
    const archive = vi.fn(async () => ({ ok: true }));
    const lifecycle = new SlackSessionArchiveLifecycle({ repo, client: { conversations: { archive } }, delaySeconds: 30, now: () => 100 });

    await lifecycle.sweep();
    expect(archive).not.toHaveBeenCalled();
    expect(await repo.findBySessionId("revived")).toMatchObject({ archive_due_at: null, archived_at: null });
  });

  it("records an already archived channel as archived instead of retrying forever", async () => {
    const repo = makeSlackSessionChannelsRepo(testDbPort(makeTestDb()), () => 100);
    await repo.upsert({ session_id: "manual", channel_id: "C-manual", channel_name: "manual" });
    await repo.upsert({ session_id: "denied", channel_id: "C-denied", channel_name: "denied" });
    await repo.scheduleArchive("manual", 100);
    await repo.scheduleArchive("denied", 100);
    const slackError = (code: string) => Object.assign(new Error(`An API error occurred: ${code}`), { data: { ok: false, error: code } });
    const archive = vi.fn(async ({ channel }: { channel: string }) => {
      throw slackError(channel === "C-manual" ? "already_archived" : "not_in_channel");
    });
    const lifecycle = new SlackSessionArchiveLifecycle({ repo, client: { conversations: { archive } }, delaySeconds: 30, now: () => 100 });

    await lifecycle.sweep();
    expect((await repo.findBySessionId("manual"))?.archived_at).toBe(100);
    expect((await repo.findBySessionId("denied"))?.archived_at).toBeNull();
  });
});
