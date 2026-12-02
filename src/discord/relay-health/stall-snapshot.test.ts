import { describe, expect, it } from "vitest";
import { makeTestDb } from "../../../tests/helpers/db.js";
import { makeDiscordSessionChannelsRepo, type DiscordSessionStatus } from "../../db/discord-repo.js";
import { makeSessionMessageDeliveryRepo } from "../../db/session-message-delivery-repo.js";
import { createRelayDropRecorder } from "./drop-recorder.js";
import { makeRelayStallRepo } from "./stall-repo.js";
import { buildRelayHealthSnapshot, UNKNOWN_NO_DROP_RECORD } from "./stall-snapshot.js";

const NOW = 1_800_000_000;

function seed() {
  const db = makeTestDb();
  const channels = makeDiscordSessionChannelsRepo(db);
  const deliveries = makeSessionMessageDeliveryRepo(db);
  const addSession = (id: string, status = "active", channelStatus: DiscordSessionStatus = "active") => {
    db.prepare("INSERT INTO sessions(id, provider, repo_path, host, started_at, status, last_seen_at) VALUES (?, 'claude-code', 'r', 'h', 1, ?, 1)")
      .run(id, status);
    channels.upsert({ session_id: id, channel_id: `ch-${id}`, status: channelStatus });
  };
  const addMessage = (sessionId: string, ts: number, over: { type?: string; metadata?: unknown; content?: string; delivered?: boolean } = {}): number => {
    const metadata = over.metadata === undefined ? { phase: "final_answer" } : over.metadata;
    const row = db.prepare(
      "INSERT INTO session_messages(session_id, ts, author_type, author_label, content, metadata) VALUES (?, ?, ?, 'A', ?, ?)",
    ).run(sessionId, ts, over.type ?? "assistant", over.content ?? "answer", metadata === null ? null : JSON.stringify(metadata));
    const id = Number(row.lastInsertRowid);
    if (over.delivered) deliveries.put({ message_id: id, platform: "discord", external_id: `d${id}`, ts });
    return id;
  };
  return { db, addSession, addMessage, repo: makeRelayStallRepo(db), deliveries };
}

describe("relay stall repo and snapshot (from stored messages and delivery records only)", () => {
  it("reports ok for a session whose final answers were all delivered", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("s1");
    addMessage("s1", NOW - 1000, { delivered: true });
    const snapshot = buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW });
    expect(snapshot.summary).toEqual({ ok: 1, pending: 0, stalled: 0 });
  });

  it("reproduces the incident: stored final answers never delivered => stalled, with the unknown reason when nothing was recorded", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("s1");
    addMessage("s1", NOW - 90_000, { delivered: true, metadata: { phase: "commentary" } });
    for (let i = 0; i < 5; i += 1) addMessage("s1", NOW - 3000 + i * 100);
    const snapshot = buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW });
    const session = snapshot.sessions[0]!;
    expect(session.state).toBe("stalled");
    expect(session.undelivered).toBe(5);
    expect(session.likelyReasons).toEqual([UNKNOWN_NO_DROP_RECORD]);
  });

  it("names the recorded failure reasons for a stalled session", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("s1");
    addMessage("s1", NOW - 2000);
    const drops = createRelayDropRecorder();
    drops.record({ sessionId: "s1", reason: "not_relayable", path: "session.message" });
    drops.record({ sessionId: "s1", reason: "no_webhook", path: "session.message" });
    const session = buildRelayHealthSnapshot({ repo, drops, nowSec: NOW }).sessions[0]!;
    expect(session.likelyReasons).toEqual(["no_webhook"]);
    expect(session.drops.map((d) => d.reason)).toEqual(["no_webhook", "not_relayable"]);
  });

  it("is pending inside the grace period", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("s1");
    addMessage("s1", NOW - 30);
    expect(buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW }).sessions[0]!.state).toBe("pending");
  });

  it("does not expect commentary, tool, user or echo-style messages", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("s1");
    addMessage("s1", NOW - 2000, { metadata: { phase: "commentary" } });
    addMessage("s1", NOW - 2000, { type: "tool", metadata: { phase: "final_answer" } });
    addMessage("s1", NOW - 2000, { type: "user", metadata: { phase: "final_answer" } });
    addMessage("s1", NOW - 2000, { content: "[変化なし]" });
    addMessage("s1", NOW - 2000, { metadata: null });
    expect(buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW }).sessions[0]!.state).toBe("ok");
  });

  it("ignores sessions without an active Discord surface and ended sessions", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("ended", "ended");
    addSession("nochannel", "active", "ended");
    addMessage("ended", NOW - 2000);
    addMessage("nochannel", NOW - 2000);
    expect(buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW }).sessions).toEqual([]);
  });

  it("orders stalled sessions first and honors the include filter", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("fine");
    addMessage("fine", NOW - 1000, { delivered: true });
    addSession("broken");
    addMessage("broken", NOW - 2000);
    addSession("other");
    addMessage("other", NOW - 2000);
    const all = buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW });
    expect(all.sessions.map((s) => s.state)).toEqual(["stalled", "stalled", "ok"]);
    const only = buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW, include: (id) => id === "broken" });
    expect(only.sessions.map((s) => s.sessionId)).toEqual(["broken"]);
  });

  it("gives the same verdict after a restart because it reads only the database (empty drop recorder)", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("s1");
    addMessage("s1", NOW - 2000);
    const before = buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW });
    const after = buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW });
    expect(after.sessions[0]!.state).toBe(before.sessions[0]!.state);
  });

  it("never exposes message content", () => {
    const { addSession, addMessage, repo } = seed();
    addSession("s1");
    addMessage("s1", NOW - 2000, { content: "TOP-SECRET-BODY" });
    const json = JSON.stringify(buildRelayHealthSnapshot({ repo, drops: createRelayDropRecorder(), nowSec: NOW }));
    expect(json).not.toContain("TOP-SECRET-BODY");
  });
});
