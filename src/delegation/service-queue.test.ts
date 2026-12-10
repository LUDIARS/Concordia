/**
 * DelegationService × DelegationQueue の結合 (invoke → queued → drain → spawn)。
 * service 単体の render/spawn は service.test.ts、 スロット計算は queue.test.ts。
 */

import { describe, it, expect, beforeEach, afterEach } from "vitest";
import { mkdtempSync, rmSync, existsSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo } from "../db/delegation-repo.js";
import { DelegationService } from "./service.js";
import { DelegationQueue } from "./queue.js";
import type { TaskStore } from "../taskflow/store.js";
import type { TaskDocument } from "../taskflow/types.js";

describe("delegation queue × service", () => {
  let repo: DelegationRepo;
  let service: DelegationService;
  let queue: DelegationQueue;
  let promptsDir: string;
  let spawnCalls: number;
  let maxConcurrency: number;

  beforeEach(async () => {
    promptsDir = mkdtempSync(join(tmpdir(), "concordia-queue-"));
    repo = new DelegationRepo(testDbPort(makeTestDb()));
    await repo.upsertTemplate({
      call_name: "impl-from-design",
      title: "実装",
      target_provider: "codex",
      prompt_template: "実装して: ${task}",
      input_schema: [{ name: "task", type: "string", required: true }],
    });
    spawnCalls = 0;
    maxConcurrency = 1;
    service = new DelegationService({ refuseLaunch: () => null,
      repo,
      promptsDir,
      spawn: () => {
        spawnCalls += 1;
        return { ok: true, pid: 4242, command: ["codex"] };
      },
    });
    queue = new DelegationQueue({
      repo,
      sessions: { findSession: () => null },
      resolveMaxConcurrency: () => maxConcurrency,
      spawnQueued: (run) => service.spawnQueuedRun(run),
    });
    service.setQueue(queue);
  });

  afterEach(() => rmSync(promptsDir, { recursive: true, force: true }));

  it("上限内なら即 spawn する", async () => {
    const r = await service.invoke({ call_name: "impl-from-design", args: { task: "A" } });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.queued).toBe(false);
    expect(r.run.status).toBe("spawned");
    expect(r.spawn_pid).toBe(4242);
    expect(spawnCalls).toBe(1);
  });

  it("producer-only mode は空きスロットがあっても spawn せず永続キューへ渡す", async () => {
    const producerQueue = new DelegationQueue({
      repo,
      sessions: { findSession: () => null },
      resolveMaxConcurrency: () => 0,
      spawnQueued: (run) => service.spawnQueuedRun(run),
      producerOnly: () => true,
    });
    service.setQueue(producerQueue);
    const result = await service.invoke({ call_name: "impl-from-design", args: { task: "worker" } });
    expect(result.ok && result.queued).toBe(true);
    expect(spawnCalls).toBe(0);
    if (result.ok) expect(result.run.status).toBe("queued");
  });

  it("queues scheduled Actio implementation with a stable run ID even while the queue has capacity", async () => {
    const document = { repoPath: promptsDir, path: "actio:task", runtime: { status: "pending" } } as TaskDocument;
    const scheduled = new DelegationService({ refuseLaunch: () => null,
      repo, promptsDir, spawn: () => { throw new Error("queue must own spawning"); },
      taskStore: (): TaskStore => ({
        read: async () => document,
        create: async () => { throw new Error("existing reference only"); },
        relativePath: (task) => task.path,
        scan: async () => [],
        findForProject: async () => [],
        findByRelativePath: async () => ({ status: "pending" }),
        writeRemainingTasks: async () => { throw new Error("unrelated to queueing"); },
      }),
    });
    scheduled.setQueue(queue);
    const result = await scheduled.invoke({
      call_name: "impl-from-design", cwd: promptsDir, reserved_run_id: "scheduled-run",
      pending_task_queue: true, expected_task_revision: "reviewed",
      args: { task: "A", taskflow_reference: "actio:task" },
    });
    expect(result).toMatchObject({ ok: true, queued: true, run: { id: "scheduled-run", status: "queued" } });
    expect(JSON.parse((await repo.findRun("scheduled-run"))!.args_json)).toMatchObject({ taskflow_reference: "actio:task" });
  });

  it("persists a caller-owned scheduled run before spawning and rejects an unbound request", async () => {
    const request = {
      call_name: "impl-from-design", args: { task: "Regression" },
      reserved_run_id: "regression-run", scheduled_run_queue: true,
    };
    expect(await service.invoke(request)).toMatchObject({ ok: false });
    expect(await repo.findRun("regression-run")).toBeNull();
    expect(await service.invoke({ ...request, task_binding: "caller" })).toMatchObject({
      ok: true, queued: true, run: { id: "regression-run", status: "queued" },
    });
    expect(spawnCalls).toBe(0);
  });

  it("上限に達していたら spawn せず queued にする (prompt file も作らない)", async () => {
    await service.invoke({ call_name: "impl-from-design", args: { task: "A" } });
    const r = await service.invoke({
      call_name: "impl-from-design",
      args: { task: "B" },
      subsidiary_id: "subsidiary-1",
    });
    expect(r.ok).toBe(true);
    if (!r.ok) return;

    expect(r.queued).toBe(true);
    expect(r.queue_position).toBe(1);
    expect(r.run.status).toBe("queued");
    expect(r.run.subsidiary_id).toBe("subsidiary-1");
    expect(r.spawn_pid).toBeNull();
    expect(spawnCalls).toBe(1); // 2 件目は起動していない
    // 起動時までは副作用を作らない (prompt file は spawn 直前に書く)。
    expect(existsSync(r.run.prompt_file_path)).toBe(false);
    // 起動入力は payload に退避されている。
    expect(r.run.queue_payload_json).toBeTruthy();
    const payload = JSON.parse(r.run.queue_payload_json!) as { startedAt?: number };
    expect(payload.startedAt).toBe(r.run.created_at);
  });

  it("スロットが空いたら drain が queued を起動し、 payload を落とす", async () => {
    const first = await service.invoke({ call_name: "impl-from-design", args: { task: "A" } });
    const second = await service.invoke({ call_name: "impl-from-design", args: { task: "B" } });
    expect(second.ok && second.queued).toBe(true);
    if (!first.ok || !second.ok) return;

    // 1 件目が完了 → スロットが空く。
    await repo.updateRunStatus(first.run.id, "completed");
    await queue.drain();

    const after = (await repo.findRun(second.run.id))!;
    expect(after.status).toBe("spawned");
    expect(after.spawn_pid).toBe(4242);
    expect(after.spawn_worktree_state).toBe("none-by-design");
    expect(after.queue_payload_json).toBeNull();
    expect(spawnCalls).toBe(2);
    // 起動時に prompt file が書かれる (run.id と同名 = 事前確保した path)。
    expect(existsSync(after.prompt_file_path)).toBe(true);
    // 起動プロンプトは queued 時に render 済みのものがそのまま使われる。
    expect(after.rendered_prompt).toContain("実装して: B");
  });

  it("spawn=false (render のみ) はキューを通らない", async () => {
    await service.invoke({ call_name: "impl-from-design", args: { task: "A" } });
    const r = await service.invoke({ call_name: "impl-from-design", args: { task: "B" }, spawn: false });
    expect(r.ok).toBe(true);
    if (!r.ok) return;
    expect(r.queued).toBe(false);
    expect(r.run.status).toBe("pending");
  });

  it("rechecks quota at dequeue and records the replacement provider", async () => {
    await repo.upsertTemplate({ call_name: "astra", title: "Astra", target_provider: "codex",
      model: "gpt-6-astra", prompt_template: "${task}", input_schema: [] });
    let claudeUsed = 0;
    const windows = (used: number) => [{ used, reset: null }, { used, reset: null }];
    service = new DelegationService({ refuseLaunch: () => null, repo, promptsDir,
      modelQuota: async () => ({ claude: windows(claudeUsed), codex: windows(0) }),
      spawn: () => ({ ok: true, pid: 4242, command: ["stub"] }),
    });
    service.setQueue(queue);
    await service.invoke({ call_name: "impl-from-design", args: { task: "A" } });
    const queued = await service.invoke({ origin: "self", call_name: "impl-from-design", args: { task: "B" },
      overrides: { provider: "claude", model: "claude-opus-5-5" } });
    expect(queued.ok && queued.queued).toBe(true);
    if (!queued.ok) return;
    claudeUsed = 100;
    maxConcurrency = 2;
    await queue.drain();
    expect(await repo.findRun(queued.run.id)).toMatchObject({ status: "spawned",
      target_provider: "codex", effective_model: "gpt-6-astra" });
  });
});
