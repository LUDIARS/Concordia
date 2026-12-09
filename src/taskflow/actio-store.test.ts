/** @implements spec/feature/task-workflow-v3.md — Actio content authority, Cc keeps references only */

import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import type { ActioBinding } from "./actio-binding.js";
import { ActioTaskStore } from "./actio-store.js";
import { ACTIO_WORKFLOW_SOURCE, type ActioWorkflowClient, type ActioWorkflowTask } from "./actio-task-client.js";
import { TaskflowStateStore } from "./state-store.js";
import type { TaskStatus } from "./types.js";

const HQ: ActioBinding = {
  repoPath: "E:/Document/Ars/Concordia", project: "Concordia", projectId: "project-1",
  ownerId: "owner-1", tokenEnv: "CONCORDIA_ACTIO_TASK_TOKEN", subsidiaryId: null, teamId: null,
};
const SUB: ActioBinding = {
  ...HQ, project: "Concordia", projectId: "project-2", subsidiaryId: "sub-1", teamId: "team-1",
};

function task(overrides: Partial<ActioWorkflowTask> = {}): ActioWorkflowTask {
  return {
    id: "task-1", title: "タイトル", description: "本文",
    projectId: HQ.projectId, ownerId: HQ.ownerId, teamId: null, status: "open",
    source: ACTIO_WORKFLOW_SOURCE, sourceRef: "ref", pluginId: ACTIO_WORKFLOW_SOURCE,
    pluginPayload: { version: 3, kind: "調査", memory_links: ["mem-1", 7] },
    createdAt: "2026-09-21T09:30:00.000Z", deadline: "2026-09-22T00:00:00.000Z",
    ...overrides,
  };
}

type CreateInput = Parameters<ActioWorkflowClient["create"]>[1];

function fixture(bindings: ActioBinding[] = [HQ], override: Partial<ActioWorkflowClient> = {}) {
  const state = new TaskflowStateStore(testDbPort(makeTestDb()));
  const list = vi.fn(async (_binding: ActioBinding) => [task()]);
  const get = vi.fn(async (_binding: ActioBinding, _id: string) => task());
  const create = vi.fn(async (_binding: ActioBinding, _input: CreateInput) => ({ task: task(), existed: false }));
  const setStatus = vi.fn(async (_binding: ActioBinding, id: string, _status: TaskStatus) => task({ id, status: "done" }));
  const client = { list, get, create, setStatus, ...override } as unknown as ActioWorkflowClient;
  return { state, list, get, create, setStatus, store: new ActioTaskStore(() => bindings, client, state) };
}

describe("ActioTaskStore", () => {
  it("presents an Actio task as a reference-only document", async () => {
    const { store } = fixture();

    const [document] = await store.scan();

    expect(document).toMatchObject({
      path: "actio:task-1", repoPath: HQ.repoPath, title: "タイトル", body: "本文",
      frontmatter: { task: "task-1", project: "Concordia", kind: "調査", created: "2026-09-21", memory_links: ["mem-1"] },
      runtime: { status: "pending", subsidiary_id: null, actio_task_id: "task-1" },
    });
    expect(store.relativePath(document!)).toBe("actio:task-1");
  });

  it("filters a project listing by the requested statuses", async () => {
    const { store } = fixture([HQ], { list: async () => [task(), task({ id: "task-2", status: "done" })] });

    expect(await store.findForProject("concordia", ["done"])).toHaveLength(1);
    expect(await store.findForProject("concordia")).toHaveLength(2);
  });

  it("reads categories and assignment state for auto-loop without creating taskflow rows", async () => {
    const category = " 運用,改善 ";
    const tasks = [task({ category }), task({ id: "assigned", category: "運用", status: "in_progress",
      pluginPayload: { working_session_id: "worker" } })];
    const { store, state } = fixture([HQ, SUB], { list: async (binding) => {
      expect(binding).toEqual(HQ);
      return tasks;
    }, get: async () => tasks[0]! });

    expect(await store.listForAutoLoop(HQ.repoPath)).toEqual([
      expect.objectContaining({ reference: "actio:task-1", category, status: "pending", assigned: false }),
      expect.objectContaining({ reference: "actio:assigned", category: "運用", status: "delegated", assigned: true }),
    ]);
    expect(await state.find({ repoPath: HQ.repoPath, taskPath: "actio:task-1" })).toBeNull();
    expect((await store.read(HQ.repoPath, "actio:task-1", null)).frontmatter.category).toBe(category);
  });

  it("reads only the selected project's tasks even if a custom reader ignores scope", async () => {
    const other = { ...HQ, project: "Other", repoPath: "E:/Other", projectId: "other" };
    const { store, list } = fixture([other, HQ]);
    expect(await store.scan({ project: "CONCORDIA" })).toHaveLength(1);
    expect(list).toHaveBeenCalledTimes(1);
    expect(list).toHaveBeenCalledWith(HQ);
    list.mockClear();
    expect(await store.scan({ project: "missing" })).toEqual([]);
    expect(list).not.toHaveBeenCalled();
    expect(await store.scan()).toHaveLength(2);
  });

  it("stops fetching pages and projects once the filtered limit is reached", async () => {
    const later = { ...HQ, project: "Other", repoPath: "E:/Other", projectId: "other" };
    const listPages = vi.fn(async function* (_binding: ActioBinding) {
      yield [task({ id: "pending" })];
      yield [task({ id: "done", status: "done" })];
      throw new Error("unexpected next page");
    });
    const { store, list } = fixture([HQ, later], { listPages });

    const rows = await store.scan(undefined, { count: 1, matches: (document) => document.runtime?.status === "done" });

    expect(rows.map((row) => row.path)).toEqual(["actio:done"]);
    expect(listPages).toHaveBeenCalledTimes(1);
    expect(listPages).toHaveBeenCalledWith(HQ);
    expect(list).not.toHaveBeenCalled();
  });

  /** A task file path is not a reference; following one would reopen the file route. */
  it("refuses a legacy Markdown reference", async () => {
    const { store } = fixture();

    await expect(store.findByRelativePath(HQ.repoPath, "spec/tasks/2026-09-21-x.md"))
      .rejects.toThrow("Legacy task file references require explicit Actio migration");
  });

  it("reads a status through the Actio reference", async () => {
    const { store } = fixture([HQ], { get: async () => task({ status: "in_progress" }) });

    expect(await store.findByRelativePath(HQ.repoPath, "actio:task-1")).toEqual({ status: "delegated" });
    expect((await store.read(HQ.repoPath, "actio:task-1", null))?.frontmatter.actio_status).toBe("in_progress");
  });

  it("preserves Actio blocked status alongside the legacy workflow status", async () => {
    const { store } = fixture([HQ], { get: async () => task({ status: "blocked" }) });
    const document = await store.read(HQ.repoPath, "actio:task-1", null);
    expect(document?.frontmatter.actio_status).toBe("blocked");
  });

  it("resolves the binding by project name and by repository path", async () => {
    const { store, get, list } = fixture();

    await store.read(HQ.repoPath, "actio:task-1", null);
    await store.findForProject("CONCORDIA");

    expect(get.mock.calls[0]![0]).toEqual(HQ);
    expect(list.mock.calls[0]![0]).toEqual(HQ);
  });

  /** An ambiguous or absent binding must stop the operation, never pick a default. */
  it("stops when the binding is missing or ambiguous", async () => {
    const missing = fixture([]);
    await expect(missing.store.findForProject("concordia"))
      .rejects.toThrow("Actio task project binding missing or ambiguous");

    const ambiguous = fixture([HQ, { ...HQ, projectId: "project-3" }]);
    await expect(ambiguous.store.findForProject("concordia"))
      .rejects.toThrow("Actio task project binding missing or ambiguous");
  });

  it("selects the subsidiary binding when an organization is given", async () => {
    const { store, get } = fixture([HQ, SUB]);

    await store.read(HQ.repoPath, "actio:task-1", "sub-1");

    expect(get.mock.calls[0]![0]).toEqual(SUB);
  });

  it("creates a task and returns its reference", async () => {
    const { store, create } = fixture();

    const document = await store.create({
      repoPath: HQ.repoPath, subsidiaryId: null, sourceRef: "session:s1:req-1",
      title: "タイトル", body: "本文", kind: "実装", memoryLinks: [],
    });

    expect(document.path).toBe("actio:task-1");
    expect(create.mock.calls[0]![0]).toEqual(HQ);
  });

  /** CC-AT-TEAM-02: a multi-team binding uses only an explicitly requested registered team. */
  describe("multi-team project creation", () => {
    const MULTI: ActioBinding = { ...HQ, teamCandidates: ["team-a", "team-b"] };
    const input = {
      repoPath: HQ.repoPath, subsidiaryId: null, sourceRef: "session:s1:req-1",
      title: "タイトル", body: "本文", kind: "実装", memoryLinks: [],
    };

    it("creates the task on the requested registered team", async () => {
      const create = vi.fn(async (_binding: ActioBinding, _input: CreateInput) =>
        ({ task: task({ teamId: "team-b" }), existed: false }));
      const { store } = fixture([MULTI], { create } as never);
      const document = await store.create({ ...input, teamId: "team-b" });
      expect(document.path).toBe("actio:task-1");
      expect(create.mock.calls[0]![0]).toMatchObject({ teamId: "team-b", teamCandidates: ["team-a", "team-b"] });
    });

    it("creates a team-less task when no team is requested", async () => {
      const { store, create } = fixture([MULTI]);
      await store.create(input);
      expect(create.mock.calls[0]![0]).toMatchObject({ teamId: null });
    });

    it("rejects an unregistered team before any Actio write", async () => {
      const { store, create } = fixture([MULTI]);
      await expect(store.create({ ...input, teamId: "team-x" })).rejects.toMatchObject({
        message: "Actio team is not registered for the project", candidateTeamIds: ["team-a", "team-b"],
      });
      expect(create).not.toHaveBeenCalled();
    });

    it("names the candidate teams when Actio refuses a team-less task", async () => {
      const { store } = fixture([MULTI], {
        create: vi.fn(async () => { throw new Error("Actio task request rejected (400)"); }),
      } as never);
      await expect(store.create(input)).rejects.toMatchObject({
        message: "Actio task request rejected (400)", candidateTeamIds: ["team-a", "team-b"],
      });
    });

    it("keeps single-team and personal bindings unchanged without a request", async () => {
      const { store, create } = fixture([{ ...HQ, teamId: "team-1" }]);
      await store.create(input);
      expect(create.mock.calls[0]![0]).toEqual({ ...HQ, teamId: "team-1" });
      await expect(store.create({ ...input, teamId: "team-2" })).rejects.toThrow("not registered");
    });
  });

  it("writes a status through the client", async () => {
    const { store, setStatus } = fixture();

    await store.updateStatus(HQ.repoPath, "actio:task-1", "done", null);

    expect(setStatus).toHaveBeenCalledWith(HQ, "task-1", "done");
  });

  it("projects confirmed creates and status changes into both overview scopes before listing again", async () => {
    const listForOverview = vi.fn(async () => ({ tasks: [task()] }));
    const create = vi.fn(async () => ({ task: task({ id: "new-task" }), existed: false }));
    const { store } = fixture([HQ], { create, listForOverview });
    const original = await store.scanForOverview();
    expect(original.documents[0]?.body).toBe("");
    await store.scanForOverview({ project: "Concordia" });

    // Keep the invalidated list pending so the assertions exercise the write projection.
    listForOverview.mockImplementation(() => new Promise(() => {}));
    await store.create({ repoPath: HQ.repoPath, subsidiaryId: null, sourceRef: "new",
      title: "タイトル", body: "本文", kind: "調査", memoryLinks: [] });
    await store.updateStatus(HQ.repoPath, "actio:task-1", "done", null);

    for (const scope of [undefined, { project: "Concordia" }]) {
      const result = await store.scanForOverview(scope);
      expect(result.documents).toMatchObject([
        { path: "actio:task-1", runtime: { status: "done" } },
        { path: "actio:new-task", runtime: { status: "pending" }, body: "" },
      ]);
      expect(result.freshness).toMatchObject({ stale: true, refreshing: true });
    }
  });

  it("requires an Actio reference before touching a status", async () => {
    const { store } = fixture();

    await expect(store.updateStatus(HQ.repoPath, "spec/tasks/x.md", "done", null))
      .rejects.toThrow("Actio task reference required");
  });

  /** One delegation per task: a second run must inspect the first instead of racing it. */
  it("claims a task for one delegation run and releases it again", async () => {
    const { store } = fixture();
    const [document] = await store.scan();

    await store.associate(document!, "run-1", "session-1");
    await expect(store.associate(document!, "run-2", "session-2")).rejects.toThrow("Actio task already associated with a delegation; inspect that run before retry");

    await store.releaseExecution("run-1");
    await expect(store.associate(document!, "run-2", "session-2")).resolves.not.toThrow();
  });

  it("derives a stable identity per remaining item so a retry does not duplicate it", async () => {
    const created = new Set<string>();
    const { store } = fixture([HQ], {
      create: async (_binding: ActioBinding, input: CreateInput) => {
        const existed = created.has(input.sourceRef);
        created.add(input.sourceRef);
        return { task: task({ id: input.title, title: input.title }), existed };
      },
    });
    const input = {
      repoPath: HQ.repoPath, sourceRunId: "run-1", project: "Concordia", subsidiaryId: null,
      remaining: [{ title: "残り1", note: "理由", scope_dirs: ["src/taskflow"] }, { title: "残り2" }],
    };

    expect(await store.writeRemainingTasks(input)).toEqual({ created: ["actio:残り1", "actio:残り2"], existed: [] });
    expect(await store.writeRemainingTasks(input)).toEqual({ created: [], existed: ["actio:残り1", "actio:残り2"] });
  });
});
