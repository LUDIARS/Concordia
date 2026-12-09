import { describe, it, expect, beforeEach } from "vitest";
import { makeTestDb, testDbPort } from "./helpers/db.js";
import { makeDiscordSessionChannelsRepo } from "../src/db/discord-repo.js";
import { SessionsRepo } from "../src/db/sessions-repo.js";

function fresh(): SessionsRepo {
  const db = makeTestDb();
  return new SessionsRepo(testDbPort(db));
}

describe("SessionsRepo", () => {
  let repo: SessionsRepo;
  beforeEach(() => { repo = fresh(); });

  it("lists connected ended pending requests independently of heartbeat for deadline recovery", async () => {
    await repo.insertSession({ id: "connected-end", provider: "claude-code", repo_path: "/tmp/foo",
      repo_origin: null, branch: "main", host: "h1", started_at: 100, last_seen_at: 99999,
      transcript_path: null, metadata: JSON.stringify({ session_end_pending_at: 100 }), });
    await repo.setStatus("connected-end", "ended", 200, 200);
    await repo.incrementWsClients("connected-end");
    expect((await repo.findEndedWithPendingMarkerOlderThan(200, "session_end_pending_at")).map((row) => row.id)).toEqual(["connected-end"]);
    expect(await repo.findEndedWithPendingMarkerOlderThan(99, "session_end_pending_at")).toEqual([]);
  });

  it("inserts and finds a session", async () => {
    await repo.insertSession({
      id: "s1", provider: "claude-code", repo_path: "/tmp/foo",
      repo_origin: "https://github.com/x/foo", branch: "main", host: "h1",
      started_at: 100, last_seen_at: 100, transcript_path: null, metadata: null,
    });
    const s = await repo.findSession("s1");
    expect(s?.status).toBe("active");
    expect(s?.host).toBe("h1");
  });

  it("findActivePeers matches by repo_path, excludes self and inactive", async () => {
    const base = {
      provider: "claude-code" as const, repo_path: "/x",
      repo_origin: null, host: "h", started_at: 1, last_seen_at: 1,
      branch: "main", transcript_path: null, metadata: null,
    };
    await repo.insertSession({ ...base, id: "a" });
    await repo.insertSession({ ...base, id: "b" });
    await repo.insertSession({ ...base, id: "c" });
    await repo.setStatus("c", "ended", 2, 2);
    // 別 repo_path のセッションは peer に含まれない
    await repo.insertSession({ ...base, id: "d", repo_path: "/y" });
    const peers = await repo.findActivePeers("/x", "a");
    expect(peers.map((p) => p.id).sort()).toEqual(["b"]);
  });

  it("finds lost candidates by repo_path+host", async () => {
    await repo.insertSession({
      id: "a", provider: "claude-code", repo_path: "/x", repo_origin: null,
      branch: null, host: "h1", started_at: 1, last_seen_at: 1,
      transcript_path: null, metadata: null,
    });
    await repo.setStatus("a", "lost", 100);
    const cands = await repo.findLostCandidates("/x", "h1");
    expect(cands.map((s) => s.id)).toEqual(["a"]);
    expect(await repo.findLostCandidates("/x", "different-host")).toEqual([]);
    expect(await repo.findLostCandidates("/other-path", "h1")).toEqual([]);
  });

  it("patchSession can update repo_path, repo_origin, and transcript_path", async () => {
    await repo.insertSession({
      id: "a", provider: "claude-code", repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 1, last_seen_at: 1,
      transcript_path: null, metadata: null,
    });
    await repo.patchSession("a", {
      repo_path: "/x/sub",
      repo_origin: "https://example/r.git",
      transcript_path: "/provider/sessions/a.jsonl",
    });
    const s = await repo.findSession("a");
    expect(s?.repo_path).toBe("/x/sub");
    expect(s?.repo_origin).toBe("https://example/r.git");
    expect(s?.transcript_path).toBe("/provider/sessions/a.jsonl");

    await repo.patchSession("a", { transcript_path: null });
    expect((await repo.findSession("a"))?.transcript_path).toBeNull();
  });

  it("appendEvent + recentEvents", async () => {
    await repo.insertSession({
      id: "a", provider: "claude-code", repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 1, last_seen_at: 1,
      transcript_path: null, metadata: null,
    });
    await repo.appendEvent({ session_id: "a", ts: 10, kind: "prompt", payload: { x: 1 } });
    await repo.appendEvent({ session_id: "a", ts: 20, kind: "edit", payload: { file: "f" } });
    const ev = await repo.recentEvents("a", 5);
    expect(ev).toHaveLength(2);
    expect(ev[0].kind).toBe("edit");
  });

  it("latestEventsByKind returns the newest matching event per session", async () => {
    const base = {
      provider: "claude-code" as const,
      repo_path: "/x",
      repo_origin: null,
      branch: null,
      host: "h",
      started_at: 1,
      last_seen_at: 1,
      transcript_path: null,
      metadata: null,
    };
    await repo.insertSession({ ...base, id: "a" });
    await repo.insertSession({ ...base, id: "b" });
    await repo.appendEvent({ session_id: "a", ts: 10, kind: "prompt", payload: { summary: "old" } });
    await repo.appendEvent({ session_id: "a", ts: 20, kind: "edit", payload: { file: "f" } });
    await repo.appendEvent({ session_id: "a", ts: 30, kind: "prompt", payload: { summary: "new" } });
    await repo.appendEvent({ session_id: "b", ts: 15, kind: "prompt", payload: { summary: "other" } });

    const rows = await repo.latestEventsByKind(["a", "b"], "prompt");
    const payloadBySession = new Map(rows.map((ev) => [ev.session_id, JSON.parse(ev.payload)]));
    expect(payloadBySession.get("a")).toEqual({ summary: "new" });
    expect(payloadBySession.get("b")).toEqual({ summary: "other" });
  });

  it("findStaleActive picks only active before cutoff", async () => {
    await repo.insertSession({
      id: "a", provider: "claude-code", repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 0, last_seen_at: 50,
      transcript_path: null, metadata: null,
    });
    await repo.insertSession({
      id: "b", provider: "claude-code", repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 0, last_seen_at: 200,
      transcript_path: null, metadata: null,
    });
    const stale = await repo.findStaleActive(100);
    expect(stale.map((s) => s.id)).toEqual(["a"]);
  });

  it("findStaleActive judges API consultations (consult-api) by their own cutoff", async () => {
    for (const [id, provider, lastSeen] of [["cli", "claude-code", 50], ["api-idle", "consult-api", 50], ["api-old", "consult-api", 5]] as const) {
      await repo.insertSession({
        id, provider, repo_path: "/x", repo_origin: null, branch: null, host: "h", started_at: 0, last_seen_at: lastSeen,
        transcript_path: null, metadata: null,
      });
    }
    expect((await repo.findStaleActive(100, 10)).map((s) => s.id).sort()).toEqual(["api-old", "cli"]);
    expect((await repo.findStaleActive(100)).map((s) => s.id).sort()).toEqual(["api-idle", "api-old", "cli"]);
  });

  it("abandonLost flips lost rows older than cutoff", async () => {
    await repo.insertSession({
      id: "a", provider: "claude-code", repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 0, last_seen_at: 10,
      transcript_path: null, metadata: null,
    });
    await repo.setStatus("a", "lost", 10);
    expect(await repo.abandonLost(20)).toBe(1);
    expect((await repo.findSession("a"))?.status).toBe("abandoned");
  });

  it("purgeStale deletes stale lost rows but never rows with a live WS client", async () => {
    const base = {
      provider: "claude-code" as const, repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 0, last_seen_at: 10,
      transcript_path: null, metadata: null,
    };
    // 生きた WS を持つ lost セッション: purge すると reaper の保護が消え、
    // 動作中の process tree が「記録なき孤児」として kill される — 消してはいけない。
    await repo.insertSession({ ...base, id: "alive" });
    expect(await repo.incrementWsClients("alive")).toBe(1);
    // incrementWsClients は last_seen_at を現在時刻へ進めるため、 setStatus で
    // cutoff より古い last_seen に戻し「stale だが WS は生きている」状態を作る。
    await repo.setStatus("alive", "lost", 10);
    // WS が居ない stale lost は従来どおり purge 対象。
    await repo.insertSession({ ...base, id: "dead" });
    await repo.setStatus("dead", "lost", 10);

    expect(await repo.purgeStale(100)).toBe(1);
    expect(await repo.findSession("alive")).not.toBeNull();
    expect(await repo.findSession("dead")).toBeNull();
  });

  it("ends the Discord channel row when purgeStale deletes its session", async () => {
    const db = makeTestDb();
    const sessions = new SessionsRepo(testDbPort(db));
    const channels = makeDiscordSessionChannelsRepo(testDbPort(db));
    await sessions.insertSession({
      id: "stale", provider: "codex-cli", repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 1, last_seen_at: 1,
      transcript_path: null, metadata: null,
    });
    await sessions.setStatus("stale", "lost", 1);
    await channels.upsert({
      session_id: "stale",
      channel_id: "c-stale",
      status: "ended",
      display_state: "active",
    });

    expect(await sessions.purgeStale(2)).toBe(1);

    expect(await sessions.findSession("stale")).toBeNull();
    expect(await channels.findBySessionId("stale")).toMatchObject({ status: "ended", display_state: "ended" });
  });

  it("ends all Discord channel rows when all sessions are truncated", async () => {
    const db = makeTestDb();
    const sessions = new SessionsRepo(testDbPort(db));
    const channels = makeDiscordSessionChannelsRepo(testDbPort(db));
    await sessions.insertSession({
      id: "active", provider: "codex-cli", repo_path: "/x", repo_origin: null,
      branch: null, host: "h", started_at: 1, last_seen_at: 1,
      transcript_path: null, metadata: null,
    });
    await channels.upsert({
      session_id: "active",
      channel_id: "c-active",
      status: "ended",
      display_state: "active",
    });

    expect(await sessions.truncateAllSessions()).toBe(1);

    expect(await sessions.findSession("active")).toBeNull();
    expect(await channels.findBySessionId("active")).toMatchObject({ status: "ended", display_state: "ended" });
  });
});
