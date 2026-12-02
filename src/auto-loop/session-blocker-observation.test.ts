import { expect, it } from "vitest";
import { observeSessionBlocker } from "./session-blocker-observation.js";
import type { TranscriptLogEntry } from "../db/transcript-logs-repo.js";

const frame = (id: number, kind: string, payload: unknown): TranscriptLogEntry =>
  ({ id, seq: id, ts: 100 + id, kind, payload });

it("observes an open command and clears it on a result or turn completion", () => {
  const start = frame(1, "tool-use", { name: "exec_command", tool_use_id: "one" });
  expect(observeSessionBlocker(null, null, [], [start]))
    .toEqual({ key: "command:one", reason: "コマンド実行", since: 101000 });
  expect(observeSessionBlocker(null, null, [], [start, frame(2, "tool-result", { tool_use_id: "one" })])).toBeNull();
  expect(observeSessionBlocker(null, null, [], [start, frame(2, "task", { status: "complete" })])).toBeNull();
});

it("uses the correct human wait clock and supersedes permission waits with later activity", () => {
  const request = { id: 1, session_id: "one", ts: 101, kind: "permission_requested", payload: '{"request_id":"perm"}' };
  expect(observeSessionBlocker(null, null, [request], [])?.since).toBe(101000);
  expect(observeSessionBlocker(null, null, [request], [frame(2, "text", {})])).toBeNull();
  expect(observeSessionBlocker(null, null, [
    request, { ...request, id: 2, ts: 102, kind: "permission_answered" },
  ], [])).toBeNull();
  expect(observeSessionBlocker(null, { active: true, summary: "判断待ち", since: 123456, task_references: [] }, [], [])?.since)
    .toBe(123456);
});
