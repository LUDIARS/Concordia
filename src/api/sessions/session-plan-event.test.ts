import { describe, expect, it, vi } from "vitest";
import type { ProviderName } from "../../shared/types.js";
import { applySessionPlanEvent, type SessionPlanEventDeps } from "./session-plan-event.js";

function setup(provider: ProviderName = "claude-code") {
  let metadata: Record<string, unknown> = {};
  const inserted: Array<Record<string, unknown>> = [];
  const events: Array<{ kind: string; payload: Record<string, unknown> }> = [];
  const applyTaskUpdate = vi.fn(() => ({ upserted: 0, completed_new: 0 }));
  const announce = vi.fn();
  const deps = {
    repo: {
      mergeMetadata: (_id: string, partial: Record<string, unknown>) => { metadata = { ...metadata, ...partial }; },
      appendEvent: (event: { kind: string; payload: Record<string, unknown> }) => { events.push({ kind: event.kind, payload: event.payload }); },
    },
    sessionTaskRecords: { applyTaskUpdate },
    chat: { insert: (message: Record<string, unknown>) => { inserted.push(message); return { id: inserted.length, ts: 1, ...message }; } },
    announce,
  } as unknown as SessionPlanEventDeps;
  const session = () => ({ id: "s1", metadata: JSON.stringify(metadata), provider });
  return { deps, session, inserted, events, applyTaskUpdate, announce, metadata: () => metadata };
}

const PLAN = { tool: "update_plan", input: { items: [{ content: "調べる", status: "in_progress" }, { content: "直す", status: "pending" }] } };

describe("applySessionPlanEvent", () => {
  it("saves the plan with its status and mirrors the steps, without posting to Discord", async () => {
    const t = setup();
    expect(await applySessionPlanEvent(t.deps, t.session(), PLAN, 100)).toEqual({ status: "作業中 (1/2): 調べる", posted: false, drop_reason: "progress_status" });
    expect(t.metadata().desktop_plan).toMatchObject({ phase: "working", status: "作業中 (1/2): 調べる" });
    expect(t.applyTaskUpdate).toHaveBeenCalledWith({
      session_id: "s1",
      nowSec: 100,
      todos: [
        { content: "調べる", activeForm: "調べる", status: "in_progress" },
        { content: "直す", activeForm: "直す", status: "pending" },
      ],
    });
    expect(t.inserted).toEqual([]);
    expect(t.announce).not.toHaveBeenCalled();
    expect(t.events).toEqual([expect.objectContaining({
      kind: "progress_status",
      payload: expect.objectContaining({
        kind: "progress_status",
        plan: expect.objectContaining({ status: "作業中 (1/2): 調べる" }),
        work_phase: expect.objectContaining({ label: "未確認" }),
      }),
    })]);
  });

  it("keeps each change in metadata and still does not post the summary", async () => {
    const t = setup();
    await applySessionPlanEvent(t.deps, t.session(), PLAN, 100);
    expect(await applySessionPlanEvent(t.deps, t.session(), PLAN, 101)).toEqual({ status: "作業中 (1/2): 調べる", posted: false, drop_reason: null });
    expect(t.events).toHaveLength(1);
    expect(await applySessionPlanEvent(t.deps, t.session(), { tool: "update_plan", input: { advance: true } }, 102))
      .toEqual({ status: "作業中 (2/2): 直す", posted: false, drop_reason: "progress_status" });
    expect(await applySessionPlanEvent(t.deps, t.session(), { tool: "wrap_up", input: { recap: "直しました。" } }, 103))
      .toEqual({ status: "完了", posted: false, drop_reason: "progress_status" });
    expect(t.events.map((event) => event.payload.plan)).toEqual([
      expect.objectContaining({ status: "作業中 (1/2): 調べる" }),
      expect.objectContaining({ status: "作業中 (2/2): 直す" }),
      expect.objectContaining({ status: "完了" }),
    ]);
    expect(t.metadata().desktop_plan).toMatchObject({ phase: "summary", status: "完了" });
    expect(t.inserted).toEqual([]);
  });

  it("ignores a payload that is not a plan call", async () => {
    const t = setup();
    expect(await applySessionPlanEvent(t.deps, t.session(), { tool: "Bash", input: {} }, 100)).toBeNull();
    expect(t.metadata()).toEqual({});
    expect(t.events).toEqual([]);
    expect(t.announce).not.toHaveBeenCalled();
  });

  it("saves an agy plan the same way and does not post it", async () => {
    const t = setup("antigravity-cli");
    expect(await applySessionPlanEvent(t.deps, t.session(), PLAN, 100)).toEqual({ status: "作業中 (1/2): 調べる", posted: false, drop_reason: "progress_status" });
    // 保存先は従来のキーのまま (デスクトップ版と同じ metadata を読む)。
    expect(t.metadata().desktop_plan).toMatchObject({ phase: "working", status: "作業中 (1/2): 調べる" });
    expect(t.applyTaskUpdate).toHaveBeenCalledWith(expect.objectContaining({ session_id: "s1", todos: expect.arrayContaining([
      { content: "調べる", activeForm: "調べる", status: "in_progress" },
    ]) }));
    expect(t.inserted).toEqual([]);
    expect(t.events).toHaveLength(1);
    expect(await applySessionPlanEvent(t.deps, t.session(), PLAN, 101)).toEqual({ status: "作業中 (1/2): 調べる", posted: false, drop_reason: null });
    expect(t.events).toHaveLength(1);
  });

  it("closes an agy plan with wrap_up: done, or waiting when blocked on the user", async () => {
    const t = setup("antigravity-cli");
    await applySessionPlanEvent(t.deps, t.session(), PLAN, 100);
    expect(await applySessionPlanEvent(t.deps, t.session(), { tool: "wrap_up", input: { recap: "調べました。", ask: "直しますか?", blocked: true } }, 101))
      .toEqual({ status: "回答待ち", posted: false, drop_reason: "progress_status" });
    expect(t.metadata().desktop_plan).toMatchObject({ phase: "waiting", status: "回答待ち" });
    expect(await applySessionPlanEvent(t.deps, t.session(), { tool: "wrap_up", input: { recap: "直しました。" } }, 102))
      .toEqual({ status: "完了", posted: false, drop_reason: "progress_status" });
    expect(t.metadata().desktop_plan).toMatchObject({ phase: "summary", status: "完了" });
    expect(t.inserted).toEqual([]);
    expect(t.announce).not.toHaveBeenCalled();
  });
});
