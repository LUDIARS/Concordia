import { describe, expect, it } from "vitest";
import type { ConcordiaEvent } from "../events.js";
import { CONCORDIA_EVENT_TYPES } from "../shared/event-schema.js";
import { EVENT_INVENTORY, parseRelayedMessage, relayedEventTypes, toRelayedMessage } from "./event-relay-inventory.js";
import { KvsSchemaError } from "./kvs-schema.js";

const ORIGIN = "0123456789abcdef";
/** 本文・人の名前・人の platform ID・パス・コマンドを持つ項目 (出さない種類が持つもの)。 出す種類の項目に入ってはならない。 */
const BODY_FIELDS = new Set([
  "text", "body", "message", "markdown", "author_label", "repo_path", "cwd", "command", "line", "payload", "tool_input",
  "question", "answer_text", "note", "resource", "branch", "channel", "channel_id", "mention_user_ids", "mention_user_id",
  "requester_user_id", "supervisor_user_id", "answerer", "title", "detail", "options", "name", "slug", "previous_task", "current_task",
]);

describe("イベントの棚卸し (SPEC-CC-KVS-EVENT-INVENTORY)", () => {
  it("events.ts のすべての種類を出す・出さないのどちらかに決めている", () => {
    expect(Object.keys(EVENT_INVENTORY).sort()).toEqual([...CONCORDIA_EVENT_TYPES].sort());
    for (const [type, entry] of Object.entries(EVENT_INVENTORY)) {
      expect(entry.emittedBy, type).not.toBe("");
      if (!entry.relay) expect(entry.reason, type).not.toBe("");
    }
  });

  it("出す種類の項目は ID・件数・状態・語・時刻だけ (本文らしい名前の項目を持たない)", () => {
    for (const type of relayedEventTypes()) {
      const entry = EVENT_INVENTORY[type];
      if (!entry.relay) throw new Error("relayed");
      for (const name of Object.keys(entry.fields)) expect(BODY_FIELDS.has(name), `${type}.${name}`).toBe(false);
      expect(entry.required, type).toContain("ts");
    }
  });

  it("本文・人の ID を持つ種類は出さない", () => {
    for (const type of ["chat.posted", "session.inject", "consultation.proposed", "question.posted", "transcript.frame", "session.message", "org_budget.owner_notice", "error.reported", "session.started"] as const) {
      expect(EVENT_INVENTORY[type].relay, type).toBe(false);
    }
  });

  it("出す種類は送って受けると同じイベントに戻る", () => {
    const samples: ConcordiaEvent[] = [
      { type: "session.lost", session_id: "sess-1", ts: 10 },
      { type: "task.enqueued", session_id: "sess-1", task_id: 4, kind: "inject", ts: 11 },
      { type: "delegation.run_changed", parent_session_id: null, run_id: "run_1", status: "running", ts: 12 },
      { type: "team.changed", event_id: "ev-1", team_id: "team-1", fields: ["name", "members"], ts: 13 },
      { type: "taskflow.completion_detected", session_id: "sess-1", pr_number: null, outcome: "merged", ts: 14 },
      { type: "pr.changed", reason: "reconcile", ts: 15 },
    ] as ConcordiaEvent[];
    for (const event of samples) {
      const message = toRelayedMessage(event, ORIGIN);
      expect(message, event.type).not.toBeNull();
      expect(parseRelayedMessage(JSON.stringify(message))).toEqual({ origin: ORIGIN, event });
    }
  });

  it("出さない種類は null を返す", () => {
    const event = { type: "chat.posted", message_id: 1, channel: "general", author_label: "someone", ts: 1, is_actionable: false } as ConcordiaEvent;
    expect(toRelayedMessage(event, ORIGIN)).toBeNull();
  });

  it("出す種類でも、 許可リストに無い項目・形の合わない値があれば断る", () => {
    const extra = { type: "session.lost", session_id: "sess-1", ts: 1, note: "free text" } as unknown as ConcordiaEvent;
    expect(() => toRelayedMessage(extra, ORIGIN)).toThrow(KvsSchemaError);
    const platformId = { type: "session.ended", session_id: "123456789012345678", ts: 1 } as ConcordiaEvent;
    expect(() => toRelayedMessage(platformId, ORIGIN)).toThrow(KvsSchemaError);
    const missing = { type: "session.ended", ts: 1 } as unknown as ConcordiaEvent;
    expect(() => toRelayedMessage(missing, ORIGIN)).toThrow(KvsSchemaError);
    expect(() => toRelayedMessage({ type: "session.ended", session_id: "sess-1", ts: 1 }, "not-hex")).toThrow(KvsSchemaError);
  });

  it("受けたメッセージが許可リストに合わなければ捨てる", () => {
    const bad = [
      "not json",
      "[]",
      JSON.stringify({ origin: ORIGIN }),
      JSON.stringify({ origin: "bad", event: { type: "session.lost", session_id: "s", ts: 1 } }),
      JSON.stringify({ origin: ORIGIN, event: { type: "chat.posted", message_id: 1, ts: 1 } }),
      JSON.stringify({ origin: ORIGIN, event: { type: "session.lost", session_id: "s", ts: 1, text: "hello" } }),
      JSON.stringify({ origin: ORIGIN, event: { type: "no.such", ts: 1 } }),
    ];
    for (const raw of bad) expect(parseRelayedMessage(raw), raw).toBeNull();
  });
});
