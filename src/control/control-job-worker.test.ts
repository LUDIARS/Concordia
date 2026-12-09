import type Database from "better-sqlite3";
import { describe, expect, it, vi } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { ControlJobsRepo } from "../db/control-jobs-repo.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { ControlJobWorker, makeControlJobExecutor } from "./control-job-worker.js";
import { testDbPort } from "../../tests/helpers/db.js";

function makeRepos(): { db: Database.Database; jobs: ControlJobsRepo; sessions: SessionsRepo } {
  const { db, port } = makeTestDbPort();
  return { db, jobs: new ControlJobsRepo(port), sessions: new SessionsRepo(testDbPort(db)) };
}

describe("durable control job queue", () => {
  it("deduplicates an active stop for the same session role and pid", async () => {
    const { jobs } = makeRepos();
    const input = {
      pid: 123,
      source: "test",
      sessionId: "s1",
      role: "lictor" as const,
      expectedCommand: null,
    };
    const first = await jobs.enqueueStopProcess(input, 1_000);
    const second = await jobs.enqueueStopProcess(input, 1_001);

    expect(second).toEqual({ id: first.id, deduplicated: true });
  });

  it("recovers a running job after its worker lease expires", async () => {
    const { jobs } = makeRepos();
    const queued = await jobs.enqueueStopProcess({
      pid: 123,
      source: "test",
      sessionId: "s1",
      role: "lictor",
      expectedCommand: null,
    }, 1_000);
    expect((await jobs.claimNext("worker-a", 1_000, 1_000))?.attempts).toBe(1);

    const recovered = await jobs.claimNext("worker-b", 1_000, 2_001);
    expect(recovered?.id).toBe(queued.id);
    expect(recovered?.attempts).toBe(2);
    expect(recovered?.lease_owner).toBe("worker-b");
  });

  it("retries transient failures and then persists success", async () => {
    const { jobs } = makeRepos();
    let now = 1_000;
    const queued = await jobs.enqueueStopProcess({
      pid: 123,
      source: "test",
      sessionId: "s1",
      role: "lictor",
      expectedCommand: null,
    }, now);
    const executor = vi.fn()
      .mockResolvedValueOnce({ ok: false, retryable: true, error: "busy" })
      .mockResolvedValueOnce({ ok: true, result: { method: "taskkill" } });
    const worker = new ControlJobWorker(jobs, { owner: "worker", now: () => now, executor });

    await worker.runOnce();
    expect((await jobs.findById(queued.id))?.status).toBe("queued");
    now = 2_001;
    await worker.runOnce();

    expect(executor).toHaveBeenCalledTimes(2);
    expect((await jobs.findById(queued.id))?.status).toBe("succeeded");
  });

  it("does not execute a job that expired while queued", async () => {
    const { jobs } = makeRepos();
    const queued = await jobs.enqueueStopProcess({
      pid: 123,
      source: "test",
      sessionId: "s1",
      role: "lictor",
      expectedCommand: null,
      ttlMs: 1_000,
    }, 1_000);
    const executor = vi.fn();
    const worker = new ControlJobWorker(jobs, { owner: "worker", now: () => 2_001, executor });

    await worker.runOnce();

    expect(executor).not.toHaveBeenCalled();
    expect((await jobs.findById(queued.id))?.status).toBe("failed");
    expect((await jobs.findById(queued.id))?.last_error).toContain("expired");
  });

  it("validates session metadata before invoking the process-tree stop", async () => {
    const { jobs, sessions } = makeRepos();
    await sessions.insertSession({
      id: "s1",
      provider: "claude-code",
      repo_path: "/repo",
      repo_origin: null,
      branch: null,
      host: "host",
      started_at: 1,
      last_seen_at: 1,
      transcript_path: null,
      metadata: JSON.stringify({
        lictor_pid: 123,
        concordia_spawn_id: "spawn-instance-1234",
        start_iso: new Date((1_000 - 60) * 1000).toISOString(),
      }),
    });
    const stopProcess = vi.fn(() => ({ ok: true as const, method: "taskkill" as const }));
    const executor = makeControlJobExecutor({
      sessions,
      stopProcess,
      isProcessAlive: () => true,
      nowSec: () => 1_000,
      scanProcesses: async () => [{
        pid: 123,
        kind: "lictor",
        sessionId: null,
        ageSec: 60,
        cmd: "lictor.mjs",
      }],
    });
    const queued = await jobs.enqueueStopProcess({
      pid: 123,
      source: "test",
      sessionId: "s1",
      role: "lictor",
      expectedCommand: null,
    }, 1_000);
    const worker = new ControlJobWorker(jobs, { owner: "worker", now: () => 1_000, executor });

    await worker.runOnce();

    expect(stopProcess).toHaveBeenCalledWith(123);
    expect((await jobs.findById(queued.id))?.status).toBe("succeeded");
  });
});
