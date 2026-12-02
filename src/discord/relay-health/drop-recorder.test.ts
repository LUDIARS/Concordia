import { describe, expect, it, vi } from "vitest";
import { isFailureDrop, FAILURE_DROP_REASONS, EXPECTED_DROP_REASONS } from "./drop-reasons.js";
import { createRelayDropRecorder, RELAY_DROP_LOG_INTERVAL_MS, reportRelayDrop } from "./drop-recorder.js";

describe("drop reasons", () => {
  it("classifies every reason as exactly one of expected or failure", () => {
    for (const reason of FAILURE_DROP_REASONS) expect(isFailureDrop(reason)).toBe(true);
    for (const reason of EXPECTED_DROP_REASONS) expect(isFailureDrop(reason)).toBe(false);
  });
});

describe("relay drop recorder", () => {
  it("counts reasons per session and merges them in totals, failures first", () => {
    const recorder = createRelayDropRecorder({ now: () => 1000 });
    recorder.record({ sessionId: "a", reason: "not_relayable", path: "session.message" });
    recorder.record({ sessionId: "a", reason: "not_relayable", path: "session.message" });
    recorder.record({ sessionId: "a", reason: "no_webhook", path: "session.message" });
    recorder.record({ sessionId: "b", reason: "not_relayable", path: "session.message" });
    expect(recorder.forSession("a").map((e) => [e.reason, e.count])).toEqual([["no_webhook", 1], ["not_relayable", 2]]);
    expect(recorder.totals().map((e) => [e.reason, e.count])).toEqual([["no_webhook", 1], ["not_relayable", 3]]);
    expect(recorder.forSession("unknown")).toEqual([]);
  });

  it("asks for a log only for failures, once per session and reason per interval", () => {
    let now = 0;
    const recorder = createRelayDropRecorder({ now: () => now });
    const event = { sessionId: "a", reason: "send_failed", path: "session.message" } as const;
    expect(recorder.record(event).shouldLog).toBe(true);
    now += RELAY_DROP_LOG_INTERVAL_MS - 1;
    expect(recorder.record(event).shouldLog).toBe(false);
    now += 2;
    expect(recorder.record(event).shouldLog).toBe(true);
    expect(recorder.record({ ...event, sessionId: "b" }).shouldLog).toBe(true);
    expect(recorder.record({ sessionId: "a", reason: "not_relayable", path: "route" }).shouldLog).toBe(false);
  });

  it("keeps only the most recently touched sessions", () => {
    const recorder = createRelayDropRecorder({ maxSessions: 2 });
    recorder.record({ sessionId: "a", reason: "not_owned", path: "route" });
    recorder.record({ sessionId: "b", reason: "not_owned", path: "route" });
    recorder.record({ sessionId: "a", reason: "not_owned", path: "route" });
    recorder.record({ sessionId: "c", reason: "not_owned", path: "route" });
    expect(recorder.forSession("b")).toEqual([]);
    expect(recorder.forSession("a")).toHaveLength(1);
    expect(recorder.forSession("c")).toHaveLength(1);
  });

  it("keeps the latest failure detail per reason and merges it into totals", () => {
    const recorder = createRelayDropRecorder({ now: () => 5 });
    recorder.record({ sessionId: "a", reason: "send_failed", path: "session.message", detail: "http=400 code=50035" });
    recorder.record({ sessionId: "a", reason: "send_failed", path: "session.message" });
    expect(recorder.forSession("a")[0]).toMatchObject({ reason: "send_failed", count: 2, lastDetail: "http=400 code=50035" });
    expect(recorder.totals()[0]).toMatchObject({ reason: "send_failed", lastDetail: "http=400 code=50035" });
  });

  it("groups drops without a session under one key", () => {
    const recorder = createRelayDropRecorder();
    recorder.record({ sessionId: null, reason: "channel_unresolved", path: "chat.posted" });
    expect(recorder.totals()).toHaveLength(1);
  });
});

describe("reportRelayDrop", () => {
  it("logs failures with the reason and ids but never any message text", () => {
    const warn = vi.fn();
    const recorder = createRelayDropRecorder();
    reportRelayDrop(recorder, { warn }, { sessionId: "s1", reason: "no_webhook", path: "session.message", messageId: 9 });
    reportRelayDrop(recorder, { warn }, { sessionId: "s1", reason: "no_webhook", path: "session.message", messageId: 10 });
    reportRelayDrop(recorder, { warn }, { sessionId: "s1", reason: "not_relayable", path: "session.message", messageId: 11 });
    expect(warn).toHaveBeenCalledTimes(1);
    expect(warn.mock.calls[0]![0]).toContain("reason=no_webhook");
    expect(warn.mock.calls[0]![0]).toContain("session=s1");
    reportRelayDrop(createRelayDropRecorder(), { warn }, { sessionId: "s2", reason: "send_failed", path: "session.message", detail: "http=400 code=50035" });
    expect(warn.mock.calls[1]![0]).toContain("detail=http=400 code=50035");
  });
});
