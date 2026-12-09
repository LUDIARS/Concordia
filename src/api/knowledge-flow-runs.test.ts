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
    findRun: vi.fn(async (id: string) => (found && found.id === id ? found : null)),
    closeRun: vi.fn(async (id: string, outcome: "completed" | "failed") => ({ ...found!, id, status: outcome }) as DelegationRunRow),
    childStartedAt: vi.fn(() => 1_000),
    childMetadata: vi.fn<KnowledgeFlowRunDeps["childMetadata"]>(() => metadata),
    stopProcesses: vi.fn(async () => ({ ok: true, stopped: [10], alreadyStopped: [], failed: [] })),
    emitChanged: vi.fn(),
  } satisfies KnowledgeFlowRunDeps;
  const app = knowledgeFlowRunsRouter(deps);
  const post = (body: unknown) => app.request("/runs/complete", { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });
  return { deps, post, app };
}

it("closes an accepted knowledge-flow run as completed and stops its waiting child", async () => {
  const { deps, post } = setup(run({}));
  const res = await post({ request_key: KEY });
  expect(res.status).toBe(200);
  expect(await res.json()).toMatchObject({ ok: true, closed: true, status: "completed", stopped: [10] });
  expect(deps.closeRun).toHaveBeenCalledWith(requestKeyRunId(KEY), "completed");
  expect(deps.emitChanged).toHaveBeenCalledTimes(1);
  expect(deps.stopProcesses).toHaveBeenCalledWith('{"lictor_pid":10}');
});

it("does nothing for a run that already ended, so repeated sends are harmless", async () => {
  const { deps, post } = setup(run({ status: "completed" }));
  expect(await (await post({ request_key: KEY })).json()).toMatchObject({ ok: true, closed: false, reason: "not_active" });
  expect(deps.closeRun).not.toHaveBeenCalled();
  expect(deps.stopProcesses).not.toHaveBeenCalled();
});

it("does nothing for an unknown key", async () => {
  const { deps, post } = setup(null);
  expect(await (await post({ request_key: KEY })).json()).toMatchObject({ ok: true, closed: false, reason: "not_found" });
  expect(deps.closeRun).not.toHaveBeenCalled();
});

it("refuses to close a run that is not a knowledge-flow delegation", async () => {
  const { deps, post } = setup(run({ call_name: "codex-implement" }));
  expect((await post({ request_key: KEY })).status).toBe(403);
  expect(deps.closeRun).not.toHaveBeenCalled();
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

it("closes an abandoned attempt as failed so its waiting child stops holding a slot", async () => {
  const { deps, post } = setup(run({}));
  expect(await (await post({ request_key: KEY, outcome: "failed" })).json()).toMatchObject({ closed: true, status: "failed", stopped: [10] });
  expect(deps.closeRun).toHaveBeenCalledWith(requestKeyRunId(KEY), "failed");
});

it("closes a still-queued run so a finished or abandoned stage is not launched later", async () => {
  const { deps, post } = setup(run({ status: "queued", child_session_id: null }));
  expect(await (await post({ request_key: KEY })).json()).toMatchObject({ closed: true, status: "completed", stopped: [] });
  expect(deps.stopProcesses).not.toHaveBeenCalled();
});

it("reports when the delegate started, and null while it still waits for a slot", async () => {
  const started = setup(run({}));
  expect(await (await started.app.request("/runs/started?request_key=" + encodeURIComponent(KEY))).json()).toEqual({ started_at: 1_000 });
  const waiting = setup(run({ status: "queued", child_session_id: null }));
  expect(await (await waiting.app.request("/runs/started?request_key=" + encodeURIComponent(KEY))).json()).toEqual({ started_at: null });
  const other = setup(run({ call_name: "codex-implement" }));
  expect((await other.app.request("/runs/started?request_key=" + encodeURIComponent(KEY))).status).toBe(403);
});
