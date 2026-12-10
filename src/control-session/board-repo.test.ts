import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { ControlBoardRepo, type ControlBoardEntry } from "./board-repo.js";

function entry(sessionId: string, patch: Partial<ControlBoardEntry> = {}): ControlBoardEntry {
  return {
    session_id: sessionId, project: "Cc", branch: "feat/x", followup_state: "task-active", fingerprint: "fp1",
    unchanged_count: 0, current_task: "task", side_summary: null, side_reported_at: null,
    last_activity_at: 10, last_skip_reason: null, updated_at: 100, ...patch,
  };
}

describe("ControlBoardRepo", () => {
  it("keeps exactly one row per session and overwrites it", async () => {
    const repo = new ControlBoardRepo(testDbPort(makeTestDb()));
    await repo.upsert(entry("s1"));
    await repo.upsert(entry("s1", { unchanged_count: 3, current_task: "next", updated_at: 200 }));
    const rows = await repo.list();
    expect(rows).toHaveLength(1);
    expect(rows[0]).toMatchObject({ session_id: "s1", unchanged_count: 3, current_task: "next", updated_at: 200 });
  });

  it("keeps the digested fingerprint across overwrites", async () => {
    const repo = new ControlBoardRepo(testDbPort(makeTestDb()));
    await repo.upsert(entry("s1"));
    await repo.markDigested("s1", "fp1");
    await repo.upsert(entry("s1", { updated_at: 300 }));
    expect((await repo.find("s1"))?.digested_fingerprint).toBe("fp1");
  });

  it("keeps the classification and nudge schedule across overwrites, and stores the last skip reason", async () => {
    const repo = new ControlBoardRepo(testDbPort(makeTestDb()));
    await repo.upsert(entry("s1"));
    await repo.saveClassification("s1", {
      status: "stalled", status_reason: "待つ理由なし", classified_at: 120,
      nudge_count: 2, nudge_last_at: 110, unresponsive_reported_at: null,
    });
    await repo.upsert(entry("s1", { last_skip_reason: "前回の自動確認が未返信 (at 99)", updated_at: 300 }));
    expect(await repo.find("s1")).toMatchObject({
      status: "stalled", status_reason: "待つ理由なし", nudge_count: 2, nudge_last_at: 110,
      last_skip_reason: "前回の自動確認が未返信 (at 99)",
    });
  });

  it("removes rows of sessions that are no longer active", async () => {
    const repo = new ControlBoardRepo(testDbPort(makeTestDb()));
    await repo.upsert(entry("s1"));
    await repo.upsert(entry("s2"));
    expect(await repo.retainOnly(["s2"])).toBe(1);
    expect((await repo.list()).map((r) => r.session_id)).toEqual(["s2"]);
    await repo.clear();
    expect(await repo.list()).toEqual([]);
  });
});
