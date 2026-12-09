import { Hono } from "hono";
import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo } from "../db/delegation-repo.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import type { DelegationService } from "../delegation/service.js";
import type { TaskMdStore } from "../taskflow/md-store.js";
import { seedSessionContract } from "../contract/seed-rules.js";
import type { SessionRow } from "../shared/types.js";
import { delegationRouter } from "./delegation.js";
import { KAIZEN_DAILY_PROMPT } from "../delegation/parttimer-prompts.js";

describe("delegation partial status", () => {
  it("does not requeue the human-wait status example actually supplied to Kaizen", async () => {
    const example = KAIZEN_DAILY_PROMPT.split("\n").find((line) => line.includes("status body: {"));
    expect(example).toBeDefined();
    const payload = JSON.parse(example!.slice(example!.indexOf("{")));
    const repo = await createSourceRun(repoFor(makeTestDb()));
    const invoke = vi.fn();
    const writeRemainingTasks = vi.fn();
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      taskStore: { writeRemainingTasks } as unknown as TaskMdStore,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));
    expect((await postStatus(app, payload)).status).toBe(200);
    expect((await repo.findRun("source-run"))?.status).toBe("completed");
    expect(invoke).not.toHaveBeenCalled();
    expect(writeRemainingTasks).not.toHaveBeenCalled();
  });

  it("requeues once without advancing taskflow and notifies the parent", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    const sessions = new SessionsRepo(testDbPort(db));
    await sessions.insertSession({
      id: "parent-session",
      provider: "codex-cli",
      repo_path: "E:/repo",
      repo_origin: "LUDIARS/Concordia",
      branch: "feat/partial",
      host: "test-host",
      started_at: 1,
      last_seen_at: 1,
      transcript_path: null,
      metadata: null,
    });
    await repo.createRun({
      id: "source-run",
      template_id: null,
      call_name: "impl",
      target_provider: "codex",
      parent_session_id: "parent-session",
      args: { task: "finish" },
      rendered_prompt: "prompt",
      prompt_file_path: "E:/tmp/prompt.md",
      spawn_pid: 1,
      spawn_command: ["codex"],
      triggered_by: null,
      status: "running",
      spawn_cwd: "E:/repo",
      spawn_branch: "feat/partial",
      team_id: "team-a",
      effective_model: "gpt-5.6-sol",
      effort_level: "high",
      fast_mode: true,
    });

    const invoke = vi.fn(async (input: Parameters<DelegationService["invoke"]>[0]) => {
      const run = await repo.createRun({
        id: "residual-run",
        template_id: null,
        call_name: "impl",
        target_provider: "codex",
        parent_session_id: "parent-session",
        args: { task: "finish" },
        rendered_prompt: "residual",
        prompt_file_path: "E:/tmp/residual.md",
        spawn_pid: 2,
        spawn_command: ["codex"],
        triggered_by: "partial-requeue:source-run",
        status: "spawned",
        team_id: typeof input.options?.team === "string" ? input.options.team : null,
      });
      return { ok: true as const, run } as Awaited<ReturnType<DelegationService["invoke"]>>;
    });
    const recordEffortOutcome = vi.fn();
    const service = { invoke, recordEffortOutcome } as unknown as DelegationService;
    const onTaskflowCompleted = vi.fn(async () => undefined);
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      sessions,
      service,
      onTaskflowCompleted,
    }));
    const body = {
      status: "partial",
      remaining: [{ title: "finish API", scope_dirs: ["src/api"] }],
    };

    const first = await postStatus(app, body);
    expect(first.status).toBe(200);
    expect(invoke).toHaveBeenCalledTimes(1);
    expect(invoke).toHaveBeenCalledWith(expect.objectContaining({
      options: { team: "team-a", fast_mode: true },
      overrides: { provider: "codex", model: "gpt-5.6-sol", reasoning_effort: "high" },
    }));
    expect((await repo.findRun("residual-run"))?.team_id).toBe("team-a");
    expect(onTaskflowCompleted).not.toHaveBeenCalled();
    expect(recordEffortOutcome).not.toHaveBeenCalled();
    expect((await repo.findRun("source-run"))?.status).toBe("completed");
    expect(await sessions.eventsByKind("parent-session", "inject")).toHaveLength(1);
    expect((await sessions.eventsByKind("parent-session", "inject"))[0]?.payload).toContain("Delegation partial");

    const duplicate = await postStatus(app, body);
    expect(duplicate.status).toBe(200);
    expect(await duplicate.json()).toMatchObject({ ok: true, duplicate: true, requeued_run: null });
    expect(invoke).toHaveBeenCalledTimes(1);
    expect(await sessions.eventsByKind("parent-session", "inject")).toHaveLength(1);
  });

  it("atomically rejects a concurrent partial requeue", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    await repo.createRun({
      id: "source-run",
      template_id: null,
      call_name: "impl",
      target_provider: "codex",
      parent_session_id: null,
      args: { task: "finish" },
      rendered_prompt: "prompt",
      prompt_file_path: "E:/tmp/prompt.md",
      spawn_pid: 1,
      spawn_command: ["codex"],
      triggered_by: null,
      status: "running",
    });
    let releaseInvoke!: () => void;
    const invokeGate = new Promise<void>((resolve) => { releaseInvoke = resolve; });
    const invoke = vi.fn(async () => {
      await invokeGate;
      const run = await repo.createRun({
        id: "residual-run",
        template_id: null,
        call_name: "impl",
        target_provider: "codex",
        parent_session_id: null,
        args: { task: "finish" },
        rendered_prompt: "residual",
        prompt_file_path: "E:/tmp/residual.md",
        spawn_pid: 2,
        spawn_command: ["codex"],
        triggered_by: "partial-requeue:source-run",
        status: "spawned",
      });
      return { ok: true as const, run } as Awaited<ReturnType<DelegationService["invoke"]>>;
    });
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));
    const body = { status: "partial", remaining: [{ title: "finish API" }] };

    const first = postStatus(app, body);
    await vi.waitFor(() => expect(invoke).toHaveBeenCalledTimes(1));
    expect(await repo.listSlotOccupyingRuns()).toEqual([
      expect.objectContaining({ id: "source-run", status: "blocked" }),
    ]);
    const concurrent = await postStatus(app, body);
    expect(concurrent.status).toBe(409);
    expect(await concurrent.json()).toEqual({ error: "partial_requeue_in_progress" });
    expect(invoke).toHaveBeenCalledTimes(1);

    releaseInvoke();
    expect((await first).status).toBe(200);
    expect((await repo.findRun("source-run"))?.status).toBe("completed");
    expect((await repo.findRunByTriggeredBy("partial-requeue:source-run"))?.id).toBe("residual-run");
  });

  it("continues in the child session when the typed contract requests it", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    const sessions = new SessionsRepo(testDbPort(db));
    const child = {
      id: "child-session",
      provider: "codex-cli",
      repo_path: "E:/repo",
      repo_origin: "LUDIARS/Concordia",
      branch: "feat/partial",
      host: "test-host",
      started_at: 1,
      ended_at: null,
      status: "active",
      last_seen_at: 1,
      current_task: "finish",
      transcript_path: null,
      metadata: null,
      ws_clients: 0,
      target_project: "Concordia",
    } as SessionRow;
    const contract = seedSessionContract(child, "small fix", "discord:1");
    contract.continuation = {
      value: "in-session",
      decided_by: "human",
      rationale: "keep interactive context",
      genius_card_ids: [],
    };
    await sessions.insertSession({
      id: child.id,
      provider: child.provider,
      repo_path: child.repo_path,
      repo_origin: child.repo_origin,
      branch: child.branch,
      host: child.host,
      started_at: child.started_at,
      last_seen_at: child.last_seen_at,
      transcript_path: child.transcript_path,
      metadata: JSON.stringify({ contract }),
      target_project: child.target_project,
    });
    await repo.createRun({
      id: "source-run",
      template_id: null,
      call_name: "impl",
      target_provider: "codex",
      parent_session_id: null,
      child_session_id: child.id,
      args: { task: "finish" },
      rendered_prompt: "prompt",
      prompt_file_path: "E:/tmp/prompt.md",
      spawn_pid: 1,
      spawn_command: ["codex"],
      triggered_by: null,
      status: "running",
    });
    const invoke = vi.fn();
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      sessions,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    const response = await postStatus(app, {
      status: "partial",
      remaining: [{ title: "finish API" }],
    });

    expect(response.status).toBe(200);
    expect(invoke).not.toHaveBeenCalled();
    expect((await repo.findRun("source-run"))?.status).toBe("running");
    expect(await sessions.eventsByKind(child.id, "inject")).toHaveLength(1);
  });

  it("fails instead of requeueing when the partial-requeue depth reaches the limit", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    for (const [id, triggeredBy] of [["root-run", null], ["parent-run", "partial-requeue:root-run"], ["source-run", "partial-requeue:parent-run"]] as const) {
      await repo.createRun({
        id,
        template_id: null,
        call_name: "impl",
        target_provider: "codex",
        parent_session_id: null,
        args: { task: "finish" },
        rendered_prompt: "prompt",
        prompt_file_path: "E:/tmp/prompt.md",
        spawn_pid: 1,
        spawn_command: ["codex"],
        triggered_by: triggeredBy,
        status: "running",
      });
    }
    const invoke = vi.fn();
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    expect((await postStatus(app, {
      status: "partial",
      remaining: [{ title: "Revisor merge wait", kind: "work" }],
    })).status).toBe(200);
    expect(await repo.findRun("source-run")).toMatchObject({
      status: "failed",
      error: "partial_requeue_limit: depth=2 remaining_count=1",
    });
    expect(invoke).not.toHaveBeenCalled();
  });

  it("fails instead of requeueing when every remaining task already exists", async () => {
    const db = makeTestDb();
    const repo = await createSourceRun(repoFor(db));
    const invoke = vi.fn();
    const taskStore = {
      writeRemainingTasks: vi.fn(async () => ({ created: [], existed: ["E:/repo/spec/tasks/already-exists.md"] })),
    } as unknown as TaskMdStore;
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      taskStore,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    expect((await postStatus(app, { status: "partial", remaining: [{ title: "finish API" }] })).status).toBe(200);
    expect(await repo.findRun("source-run")).toMatchObject({ status: "failed", error: "partial_no_progress" });
    expect(invoke).not.toHaveBeenCalled();
  });

  it("completes a partial report containing only explicit or inferred wait work", async () => {
    const db = makeTestDb();
    const repo = await createSourceRun(repoFor(db));
    const invoke = vi.fn();
    const writeRemainingTasks = vi.fn();
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      taskStore: { writeRemainingTasks } as unknown as TaskMdStore,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    expect((await postStatus(app, {
      status: "partial",
      remaining: [
        { title: "external approval", kind: "wait" },
        { title: "Revisor review", note: "pending" },
      ],
    })).status).toBe(200);
    expect((await repo.findRun("source-run"))?.status).toBe("completed");
    expect(writeRemainingTasks).not.toHaveBeenCalled();
    expect(invoke).not.toHaveBeenCalled();
  });

  it("notifies the parent of a wait-only partial as partial and does not run completion follow-ups", async () => {
    const db = makeTestDb();
    const repo = new DelegationRepo(testDbPort(db));
    const sessions = new SessionsRepo(testDbPort(db));
    await sessions.insertSession({
      id: "parent-session", provider: "codex-cli", repo_path: "E:/repo", repo_origin: "LUDIARS/Concordia", branch: "main",
      host: "test-host", started_at: 1, last_seen_at: 1, transcript_path: null, metadata: null,
    });
    await repo.createRun({
      id: "source-run", template_id: null, call_name: "impl", target_provider: "codex", parent_session_id: "parent-session",
      args: { task: "finish" }, rendered_prompt: "prompt", prompt_file_path: "E:/tmp/prompt.md", spawn_pid: 1,
      spawn_command: ["codex"], triggered_by: null, status: "running", spawn_cwd: "E:/repo",
    });
    const onTaskflowCompleted = vi.fn(async () => undefined);
    const findForProject = vi.fn(async () => { throw new Error("Actio task service unavailable"); });
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo, sessions, onTaskflowCompleted,
      taskStore: { findForProject, writeRemainingTasks: vi.fn() } as unknown as TaskMdStore,
      service: { invoke: vi.fn(), recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    const response = await postStatus(app, {
      status: "partial", result: "未着手 (変更なし)",
      remaining: [{ title: "Actio の復旧待ち", kind: "wait" }],
    });
    expect(response.status).toBe(200);
    expect((await repo.findRun("source-run"))?.status).toBe("completed");
    expect((await sessions.eventsByKind("parent-session", "inject"))[0]?.payload).toContain("Delegation partial");
    expect(onTaskflowCompleted).not.toHaveBeenCalled();
    expect(findForProject).not.toHaveBeenCalled();
  });

  it("requeues when at least one remaining task was newly written", async () => {
    const db = makeTestDb();
    const repo = await createSourceRun(repoFor(db));
    const invoke = vi.fn(async () => ({ ok: true as const, run: await repo.createRun({
      id: "residual-run", template_id: null, call_name: "impl", target_provider: "codex", parent_session_id: null,
      args: { task: "finish" }, rendered_prompt: "residual", prompt_file_path: "E:/tmp/residual.md", spawn_pid: 2,
      spawn_command: ["codex"], triggered_by: "partial-requeue:source-run", status: "spawned",
    }) }));
    const writeRemainingTasks = vi.fn(async () => ({ created: ["E:/repo/spec/tasks/new.md"], existed: ["E:/repo/spec/tasks/old.md"] }));
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      taskStore: { writeRemainingTasks } as unknown as TaskMdStore,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    expect((await postStatus(app, { status: "partial", remaining: [{ title: "finish API" }] })).status).toBe(200);
    expect(writeRemainingTasks).toHaveBeenCalledWith(expect.objectContaining({ sourceRunId: "source-run" }));
    expect(invoke).toHaveBeenCalledTimes(1);
  });

  // 化けた本文は復元できず、 残作業は md → Memoria へ永続化される。 台帳へ入る前に
  // 受理を止めて送り直させる。
  it("rejects a garbled report before it can become a task file", async () => {
    const db = makeTestDb();
    const repo = await createSourceRun(repoFor(db));
    const invoke = vi.fn();
    const writeRemainingTasks = vi.fn();
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      service: { invoke, recordEffortOutcome: vi.fn() } as unknown as DelegationService,
      taskStore: { writeRemainingTasks } as unknown as TaskMdStore,
    }));

    const response = await postStatus(app, {
      status: "partial",
      remaining: [{ title: "run 01M1 ���Ғ�" }],
    });

    expect(response.status).toBe(400);
    expect(await response.json()).toMatchObject({
      error: "garbled_report",
      fields: ["remaining[0].title"],
    });
    expect(writeRemainingTasks).not.toHaveBeenCalled();
    expect(invoke).not.toHaveBeenCalled();
    expect((await repo.findRun("source-run"))?.status).toBe("running");
  });

  it("accepts a clean Japanese report", async () => {
    const db = makeTestDb();
    const repo = await createSourceRun(repoFor(db));
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      service: { invoke: vi.fn(), recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    // completed は別途 completion evidence を要求するので、 文字化け判定だけを見る
    // ために failed で送る (どちらも同じ経路を通る)。
    const response = await postStatus(app, { status: "failed", detail: "取り込みに失敗しました" });

    expect(response.status).toBe(200);
  });

  it("keeps terminal status reports idempotent even if a duplicate body is garbled", async () => {
    const db = makeTestDb();
    const repo = await createSourceRun(repoFor(db));
    await repo.updateRunStatus("source-run", "failed", "original failure");
    const app = new Hono().route("/v1/delegation", delegationRouter({
      repo,
      service: { invoke: vi.fn(), recordEffortOutcome: vi.fn() } as unknown as DelegationService,
    }));

    const response = await postStatus(app, { status: "failed", detail: "broken �" });

    expect(response.status).toBe(200);
    expect(await response.json()).toMatchObject({ ok: true, duplicate: true });
  });
});

function repoFor(db: ReturnType<typeof makeTestDb>): DelegationRepo {
  return new DelegationRepo(testDbPort(db));
}

async function createSourceRun(repo: DelegationRepo): Promise<DelegationRepo> {
  await repo.createRun({
    id: "source-run", template_id: null, call_name: "impl", target_provider: "codex", parent_session_id: null,
    args: { task: "finish" }, rendered_prompt: "prompt", prompt_file_path: "E:/tmp/prompt.md", spawn_pid: 1,
    spawn_command: ["codex"], triggered_by: null, status: "running", spawn_cwd: "E:/repo",
  });
  return repo;
}

function postStatus(app: Hono, body: unknown): Promise<Response> {
  return Promise.resolve(app.request("/v1/delegation/runs/source-run/status", {
    method: "POST",
    headers: { "content-type": "application/json" },
    body: JSON.stringify(body),
  }));
}
