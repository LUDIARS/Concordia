/** @implements spec/feature/task-workflow-v3.md — Actio task sync: runs to task many-to-one (CC-TF-SYNC-03) */

import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { TaskflowStateStore } from "./state-store.js";

const KEY = { repoPath: "E:/Document/Ars/Concordia", taskPath: "actio:t1" };

async function store(): Promise<TaskflowStateStore> {
  const state = new TaskflowStateStore(testDbPort(makeTestDb()), () => 1);
  await state.registerActioReference(KEY.repoPath, KEY.taskPath, "t1", null);
  return state;
}

describe("TaskflowStateStore.claimActioExecution", () => {
  it("keeps one run per task while the previous run is working", async () => {
    const state = await store();
    expect(await state.claimActioExecution(KEY, "run-1", null)).toBe(true);
    expect(await state.claimActioExecution(KEY, "run-1", null)).toBe(true);
    expect(await state.claimActioExecution(KEY, "run-2", null, async () => false)).toBe(false);
    expect((await state.find(KEY))?.delegation_run_id).toBe("run-1");
  });

  it("accepts a new run once the previous run is over", async () => {
    const state = await store();
    await state.claimActioExecution(KEY, "run-1", null);
    const asked: string[] = [];
    expect(await state.claimActioExecution(KEY, "run-2", "s2", async (runId) => { asked.push(runId); return true; })).toBe(true);
    expect(asked).toEqual(["run-1"]);
    expect(await state.find(KEY)).toMatchObject({ delegation_run_id: "run-2", source_session: "s2" });
  });

  it("asks whether the previous run is over inside the claim's write transaction", async () => {
    const state = await store();
    await state.claimActioExecution(KEY, "run-1", null);
    const handles: unknown[] = [];
    expect(await state.claimActioExecution(KEY, "run-2", null, async (_runId, on) => {
      handles.push(on);
      await on.query("SELECT 1");
      return true;
    })).toBe(true);
    expect(handles).toHaveLength(1);
    expect(handles[0]).toHaveProperty("mode", "write");
  });

  it("refuses an unregistered reference", async () => {
    expect(await (await store()).claimActioExecution({ ...KEY, taskPath: "actio:other" }, "run-1", null, async () => true)).toBe(false);
  });

  it("lists v3 rows for the status reconcile", async () => {
    const state = await store();
    expect(await state.actioReferences()).toEqual([{ repo_path: "e:/document/ars/concordia", task_path: "actio:t1", status: "pending", subsidiary_id: null }]);
  });
});
