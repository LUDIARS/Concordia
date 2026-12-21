import { describe, expect, it, vi } from "vitest";
import { cloudWorkRouter } from "./cloud-work.js";
import type { CloudWorkRuntime } from "../cloud-work/runtime-service.js";
import type { CloudBatchKicker } from "../cloud-work/batch-kicker.js";
import type { SessionRow } from "../shared/types.js";
import {
  generateSessionSecret,
  SESSION_SECRET_HASH_METADATA_KEY,
  SESSION_SECRET_HEADER,
  SESSION_SECRET_INVALID_ERROR,
} from "../personal-contract/session-secret.js";

const session: SessionRow = { id: "parent", provider: "codex-cli", repo_path: "repo-a", repo_origin: null,
  branch: "main", host: "test", started_at: 0, ended_at: null, status: "active", last_seen_at: 0,
  current_task: null, transcript_path: null, metadata: JSON.stringify({ subsidiary_id: "company-a" }), ws_clients: 0, target_project: "repo-a" };
function fixture() {
  const runtime = { availability: vi.fn(async () => []), submit: vi.fn(async () => ({ state: "submitted" })),
    list: vi.fn(async () => []), status: vi.fn(async () => ({ state: "submission_unknown" })),
    collect: vi.fn(async () => ({ state: "artifacts_verified" })), reconcile: vi.fn(async () => ({})), download: vi.fn(async () => Buffer.from("BLEND")) };
  const findSession = vi.fn(async (id: string) => id === session.id ? session : null);
  const app = cloudWorkRouter({ sessions: { findSession }, runtime: runtime as unknown as CloudWorkRuntime, repositoryKey: async p => p });
  return { app, runtime, findSession };
}
const body = { session_id: "parent", attemptId: "attempt-1", targetId: "target-1", taskReference: "actio:task-1",
  instruction: "Model", computeReason: "render", llmReason: "visual judgment", gpuRequired: false };
const post = (value: unknown) => ({ method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(value) });

describe("cloud delegation public boundary", () => {
  it("requires a live parent session and forwards canonical company scope", async () => {
    const f = fixture();
    expect((await f.app.request("/targets")).status).toBe(403);
    expect((await f.app.request("/targets?session_id=parent")).status).toBe(200);
    expect(f.runtime.availability).toHaveBeenCalledWith({ repositoryKey: "repo-a", subsidiaryId: "company-a" });
    f.findSession.mockResolvedValue({ ...session, status: "ended" });
    expect((await f.app.request("/runs", post(body))).status).toBe(403);
    expect(f.runtime.submit).not.toHaveBeenCalled();
  });
  it.each([{ executable: "evil" }, { repoPath: "other" }, { storage: { url: "http://internal" } }, { token: "secret" }])("does not accept client-selected execution/storage fields", async patch => {
    const f = fixture();
    expect((await f.app.request("/runs", post({ ...body, ...patch }))).status).toBe(400);
    expect(f.runtime.submit).not.toHaveBeenCalled();
  });
  it("returns accepted separately from completion and uses the same scope for collection", async () => {
    const f = fixture();
    expect((await f.app.request("/runs", post(body))).status).toBe(202);
    expect((await f.app.request("/runs/attempt-1/collect", post({ session_id: "parent" }))).status).toBe(200);
    expect(f.runtime.collect).toHaveBeenCalledWith({ repositoryKey: "repo-a", subsidiaryId: "company-a" }, "attempt-1");
  });
  it("enforces the existing launch budget gate before creating cloud work", async () => {
    const f = fixture();
    const app = cloudWorkRouter({ sessions: { findSession: f.findSession }, runtime: f.runtime as unknown as CloudWorkRuntime,
      repositoryKey: async p => p, authorizeSubmit: async () => { throw new Error("cloud_budget_exhausted"); } });
    const response = await app.request("/runs", post(body));
    expect(await response.json()).toEqual({ error: "cloud_budget_exhausted" });
    expect(f.runtime.submit).not.toHaveBeenCalled();
  });
  it("never returns arbitrary provider exception text", async () => {
    const f = fixture();
    f.runtime.submit.mockRejectedValue(new Error("Bearer secret https://signed-url"));
    const response = await f.app.request("/runs", post(body));
    expect(await response.json()).toEqual({ error: "cloud_operation_failed" });
  });
  it("downloads only through the scoped verified-artifact boundary", async () => {
    const f = fixture();
    const response = await f.app.request("/runs/attempt-1/artifacts/scene.blend?session_id=parent");
    expect(response.headers.get("content-disposition")).toBe('attachment; filename="scene.blend"');
    expect(response.headers.get("cache-control")).toBe("no-store");
    expect(f.runtime.download).toHaveBeenCalledWith({ repositoryKey: "repo-a", subsidiaryId: "company-a" }, "attempt-1", "scene.blend");
  });
});

describe("cloud batch public boundary", () => {
  const batchBody = { session_id: "parent", batchId: "render-1", targetId: "target-1", taskReference: "actio:task-1",
    instructionTemplate: "Render {{frame}}", shards: [{ frame: "1" }], computeReason: "render", llmReason: "visual judgment", gpuRequired: false };
  function batchFixture(withBatches = true) {
    const batches = { create: vi.fn(async () => ({ batchId: "render-1" })), list: vi.fn(async () => []),
      status: vi.fn(async () => ({ batchId: "render-1" })), stop: vi.fn(async () => ({ stopped: true })),
      startTick: vi.fn(), tick: vi.fn(async () => ({})) };
    const authorizeSubmit = vi.fn(async () => {});
    const app = cloudWorkRouter({ sessions: { findSession: async (id: string) => id === session.id ? session : null },
      runtime: {} as CloudWorkRuntime, repositoryKey: async p => p, authorizeSubmit,
      ...(withBatches ? { batches: batches as unknown as CloudBatchKicker } : {}) });
    return { app, batches, authorizeSubmit };
  }
  const owner = { repositoryKey: "repo-a", subsidiaryId: "company-a" };
  it("creates through the submit gates with the live session's scope", async () => {
    const f = batchFixture();
    expect((await f.app.request("/batches", post(batchBody))).status).toBe(202);
    expect(f.authorizeSubmit).toHaveBeenCalledWith("parent", owner);
    expect(f.batches.create).toHaveBeenCalledWith(owner, "parent", expect.objectContaining({ batchId: "render-1", concurrency: 1 }));
  });
  it.each([{ executable: "evil" }, { concurrency: 11 }, { attemptId: "x" }])("rejects client-selected execution fields and bounds", async patch => {
    const f = batchFixture();
    expect((await f.app.request("/batches", post({ ...batchBody, ...patch }))).status).toBe(400);
    expect(f.batches.create).not.toHaveBeenCalled();
  });
  it("accepts a batch body larger than a single run body", async () => {
    const f = batchFixture();
    const shards = Array.from({ length: 100 }, (_, i) => ({ frame: `${i}`.padEnd(400, "x") }));
    expect((await f.app.request("/batches", post({ ...batchBody, shards }))).status).toBe(202);
  });
  it("gates stop and tick by live session; only tick re-checks submit gates", async () => {
    const f = batchFixture();
    expect((await f.app.request("/batches/render-1/stop", post({ session_id: "parent" }))).status).toBe(200);
    expect(f.authorizeSubmit).not.toHaveBeenCalled();
    expect((await f.app.request("/batches/render-1/tick", post({ session_id: "parent" }))).status).toBe(202);
    expect(f.authorizeSubmit).toHaveBeenCalledOnce();
    expect(f.batches.startTick).toHaveBeenCalledWith(owner, "render-1");
    expect((await f.app.request("/batches/render-1/tick", post({ session_id: "nobody" }))).status).toBe(403);
    expect((await f.app.request("/batches/render-1?session_id=parent")).status).toBe(200);
    expect(f.batches.status).toHaveBeenCalledWith(owner, "render-1");
  });
  it("maps kicker errors to the closed vocabulary and reports absence explicitly", async () => {
    const f = batchFixture();
    f.batches.create.mockRejectedValueOnce(new Error("cloud_batch_conflict"));
    const response = await f.app.request("/batches", post(batchBody));
    expect(response.status).toBe(409);
    expect(await response.json()).toEqual({ error: "cloud_batch_conflict" });
    expect((await batchFixture(false).app.request("/batches?session_id=parent")).status).toBe(503);
  });
  it("bounds batch listing work", async () => {
    const f = batchFixture();
    expect((await f.app.request("/batches?session_id=parent&limit=50")).status).toBe(200);
    expect(f.batches.list).toHaveBeenCalledWith(owner, 50);
    expect((await f.app.request("/batches?session_id=parent&limit=51")).status).toBe(400);
  });

  it("enforces x-concordia-session-secret on cloud run and batch submissions only when enabled", async () => {
    const generated = generateSessionSecret();
    const wrong = generateSessionSecret().plaintext;
    const secretSession: SessionRow = {
      ...session,
      metadata: JSON.stringify({
        subsidiary_id: "company-a",
        [SESSION_SECRET_HASH_METADATA_KEY]: generated.hash,
      }),
    };
    let enforced = true;
    const runtime = {
      availability: vi.fn(async () => []),
      submit: vi.fn(async () => ({ state: "submitted" })),
      list: vi.fn(async () => []),
      status: vi.fn(async () => ({ state: "submission_unknown" })),
      collect: vi.fn(async () => ({ state: "artifacts_verified" })),
      reconcile: vi.fn(async () => ({})),
      download: vi.fn(async () => Buffer.from("BLEND")),
    };
    const batches = {
      create: vi.fn(async () => ({ batchId: "render-1" })),
      list: vi.fn(async () => []),
      status: vi.fn(async () => ({ batchId: "render-1" })),
      stop: vi.fn(async () => ({ stopped: true })),
      startTick: vi.fn(),
      tick: vi.fn(async () => ({})),
    };
    const app = cloudWorkRouter({
      sessions: { findSession: async (id: string) => (id === secretSession.id ? secretSession : null) },
      runtime: runtime as unknown as CloudWorkRuntime,
      batches: batches as unknown as CloudBatchKicker,
      repositoryKey: async (p) => p,
      enforceSessionSecret: () => enforced,
    });

    // 強制 ON: 秘密無し・不一致は 403 session_secret_invalid
    const missingRun = await app.request("/runs", post(body));
    expect(missingRun.status).toBe(403);
    expect(await missingRun.json()).toEqual({ error: SESSION_SECRET_INVALID_ERROR });
    const wrongRun = await app.request("/runs", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: wrong },
      body: JSON.stringify(body),
    });
    expect(wrongRun.status).toBe(403);
    expect(await wrongRun.json()).toEqual({ error: SESSION_SECRET_INVALID_ERROR });
    const missingBatch = await app.request("/batches", post(batchBody));
    expect(missingBatch.status).toBe(403);
    expect(runtime.submit).not.toHaveBeenCalled();
    expect(batches.create).not.toHaveBeenCalled();

    // 強制 ON: 秘密一致なら通る
    const okRun = await app.request("/runs", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: generated.plaintext },
      body: JSON.stringify(body),
    });
    expect(okRun.status).toBe(202);
    expect(runtime.submit).toHaveBeenCalledOnce();
    const okBatch = await app.request("/batches", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: generated.plaintext },
      body: JSON.stringify(batchBody),
    });
    expect(okBatch.status).toBe(202);
    expect(batches.create).toHaveBeenCalledOnce();

    // 強制 OFF: 秘密無しでも従来どおり通る
    enforced = false;
    expect((await app.request("/runs", post(body))).status).toBe(202);
  });
});
