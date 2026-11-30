import { expect, it, vi } from "vitest";
import type { DelegationRunRow } from "../db/delegation-repo.js";
import { requestKeyRunId } from "../delegation/request-key.js";
import { knowledgeFlowRunsRouter, type KnowledgeFlowRunDeps } from "./knowledge-flow-runs.js";

const KEY = "knowledge-flow:1:g0:fetch:a1";

function run(patch: Partial<DelegationRunRow>): DelegationRunRow {
  return { id: requestKeyRunId(KEY), call_name: "grok-knowledge-article", status: "running", child_session_id: "child", ...patch } as DelegationRunRow;
}

function setup(found: DelegationRunRow | null, metadata: string | null | undefined = '{"lictor_pid":10}') {
  const deps = {
    findRun: vi.fn((id: string) => (found && found.id === id ? found : null)),
    completeRun: vi.fn((id: string) => ({ ...found!, id, status: "completed" }) as DelegationRunRow),
    childMetadata: vi.fn(() => metadata),
    stopProcesses: vi.fn(async () => ({ ok: true, stopped: [10], alreadyStopped: [], failed: [] })),
    emitChanged: vi.fn(),
  } satisfies KnowledgeFlowRunDeps;
  const app = knowledgeFlowRunsRouter(deps);
  const post = (body: unknown) => app.request("/runs/complete", { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
  return { deps, post };
}

it("closes an accepted knowledge-flow run as completed and stops its waiting child", async () => {
  const { deps, post } = setup(run({}));
  const res = await post({ request_key: KEY });
  expect(res.status).toBe(200);
  expect(await res.json()).toMatchObject({ ok: true, closed: true, status: "completed", stopped: [10] });
  expect(deps.completeRun).toHaveBeenCalledWith(requestKeyRunId(KEY));
  expect(deps.emitChanged).toHaveBeenCalledTimes(1);
  expect(deps.stopProcesses).toHaveBeenCalledWith('{"lictor_pid":10}');
});

it("does nothing for a run that already ended, so repeated sends are harmless", async () => {
  const { deps, post } = setup(run({ status: "completed" }));
  expect(await (await post({ request_key: KEY })).json()).toMatchObject({ ok: true, closed: false, reason: "not_active" });
  expect(deps.completeRun).not.toHaveBeenCalled();
  expect(deps.stopProcesses).not.toHaveBeenCalled();
});

it("does nothing for an unknown key", async () => {
  const { deps, post } = setup(null);
  expect(await (await post({ request_key: KEY })).json()).toMatchObject({ ok: true, closed: false, reason: "not_found" });
  expect(deps.completeRun).not.toHaveBeenCalled();
});

it("refuses to close a run that is not a knowledge-flow delegation", async () => {
  const { deps, post } = setup(run({ call_name: "codex-implement" }));
  expect((await post({ request_key: KEY })).status).toBe(403);
  expect(deps.completeRun).not.toHaveBeenCalled();
  expect(deps.stopProcesses).not.toHaveBeenCalled();
});

it("closes the run without stopping anything when the child session is gone", async () => {
  const { deps, post } = setup(run({}));
  deps.childMetadata.mockReturnValue(undefined);
  expect(await (await post({ request_key: KEY })).json()).toMatchObject({ closed: true, stopped: [] });
  expect(deps.stopProcesses).not.toHaveBeenCalled();
});

it("rejects a body without a request key", async () => {
  const { post } = setup(run({}));
  expect((await post({})).status).toBe(400);
});
