/** @implements spec/feature/task-workflow.md — 2.2 登録 (reconcile) */

import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { applyMigrations } from "../db/schema.js";
import type { TaskDocument } from "./md-store.js";
import { TaskflowStateStore } from "./state-store.js";
import { testDbPort } from "../../tests/helpers/db.js";

describe("TaskflowStateStore", () => {
  it("migrates legacy runtime frontmatter once without modifying the document", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));
    const document = task({
      status: "delegated",
      source_session: "session-1",
      assignee: "neco",
      owner: "owner",
      delegation_run_id: "run-1",
      pr_number: "324",
      memoria_task_id: 797,
      actio_task_id: "actio-1",
    });

    expect(await store.readOrMigrate(document)).toMatchObject({
      status: "delegated",
      source_session: "session-1",
      assignee: "neco",
      owner: "owner",
      delegation_run_id: "run-1",
      pr_number: 324,
      memoria_task_id: "797",
      actio_task_id: "actio-1",
      memoria_registration_state: "created",
    });
    expect(document.frontmatter).toMatchObject({ status: "delegated", memoria_task_id: 797 });

    document.frontmatter.status = "cancelled";
    document.frontmatter.assignee = "changed";
    expect(await store.readOrMigrate(document)).toMatchObject({ status: "delegated", assignee: "neco" });
  });

  it("durably claims registration and only records an ID while the claim is active", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db), () => 123);
    const document = task({});

    expect(await store.claimMemoriaCreation(document)).toBe(true);
    expect(await store.claimMemoriaCreation(document)).toBe(false);
    await store.recordMemoriaTaskId(document, 42);
    expect(await store.readOrMigrate(document)).toMatchObject({ memoria_task_id: "42", memoria_registration_state: "created" });
    expect(db.prepare("SELECT updated_at FROM taskflow_task_state").get()).toEqual({ updated_at: 123 });
    await expect(store.recordMemoriaTaskId(document, 43)).rejects.toThrow("claim is not active");
  });

  it("rejects non-positive and unsafe numeric Memoria IDs without consuming the claim", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));
    const document = task({});

    expect(await store.claimMemoriaCreation(document)).toBe(true);
    await expect(store.recordMemoriaTaskId(document, -1)).rejects.toThrow("positive integer");
    await expect(store.recordMemoriaTaskId(document, Number.MAX_SAFE_INTEGER + 1)).rejects.toThrow("positive integer");
    await store.recordMemoriaTaskId(document, 42);
  });

  it("releases a definitely failed registration for a later retry", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));
    const document = task({});

    expect(await store.claimMemoriaCreation(document)).toBe(true);
    await store.releaseMemoriaCreation(document);
    expect(await store.readOrMigrate(document)).toMatchObject({ memoria_task_id: null, memoria_registration_state: "idle" });
    expect(await store.claimMemoriaCreation(document)).toBe(true);
  });

  it("rejects invalid legacy status and paths outside the repository", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));

    await expect(store.readOrMigrate(task({ status: "paused" }))).rejects.toThrow("legacy task status is invalid");
    await expect(store.readOrMigrate({
      ...task({}),
      path: "E:/outside/task.md",
    })).rejects.toThrow("inside its repository");
  });
  it("moves the task through its lifecycle instead of freezing it at migration", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));
    const document = task({});
    await store.readOrMigrate(document);
    const key = { repoPath: "E:/repo", taskPath: "spec/tasks/task.md" };

    expect(await store.update(key, {
      status: "delegated",
      delegation_run_id: "run-1",
      subsidiary_id: "subsidiary-1",
    })).toBe(true);
    expect(await store.readOrMigrate(document)).toMatchObject({
      status: "delegated",
      delegation_run_id: "run-1",
      subsidiary_id: "subsidiary-1",
    });
    expect(await store.update(key, { status: "done", pr_number: 12 })).toBe(true);
    expect(await store.find(key)).toMatchObject({ status: "done", pr_number: 12, delegation_run_id: "run-1" });
    // 明示 null は消去、 未指定は据え置き。
    expect(await store.update(key, { delegation_run_id: null })).toBe(true);
    expect(await store.find(key)).toMatchObject({
      status: "done",
      delegation_run_id: null,
      subsidiary_id: "subsidiary-1",
    });
  });

  it("reports a miss instead of creating a row for an unknown task", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));
    expect(await store.update({ repoPath: "E:/repo", taskPath: "spec/tasks/missing.md" }, { status: "done" })).toBe(false);
    expect(await store.find({ repoPath: "E:/repo", taskPath: "spec/tasks/missing.md" })).toBeNull();
  });

  it("carries state across a rename so Memoria is not registered twice", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));
    const before = task({});
    await store.readOrMigrate(before);
    await store.claimMemoriaCreation(before);
    await store.recordMemoriaTaskId(before, 42);
    await store.update({ repoPath: "E:/repo", taskPath: "spec/tasks/task.md" }, { status: "delegated" });

    const renamed: TaskDocument = { ...before, path: "E:/repo/spec/tasks/2026-08-08-task.md" };
    expect(await store.readOrMigrate(renamed)).toMatchObject({
      status: "delegated", memoria_task_id: "42", memoria_registration_state: "created",
    });
    // 移動元の行は残さない (孤児行が二重登録の種になる)。
    expect(await store.find({ repoPath: "E:/repo", taskPath: "spec/tasks/task.md" })).toBeNull();
    expect(await store.claimMemoriaCreation(renamed)).toBe(false);
  });

  it("does not guess when two tasks in a repo share a slug", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const store = new TaskflowStateStore(testDbPort(db));
    const first = task({});
    const second: TaskDocument = { ...first, path: "E:/repo/spec/tasks/task-2.md" };
    await store.readOrMigrate(first);
    // A single changed path is a rename and is intentionally rekeyed. Seed a
    // second persisted row to model the only ambiguous case: two live task
    // documents with the same slug already exist in the state table.
    db.prepare(`
      INSERT INTO taskflow_task_state(
        repo_path, task_path, task_slug, status, memoria_registration_state, updated_at
      ) VALUES (?, ?, ?, 'pending', 'idle', ?)
    `).run("e:/repo", "spec/tasks/task-2.md", second.frontmatter.task, 1);
    await store.claimMemoriaCreation(first);
    await store.recordMemoriaTaskId(first, 1);

    const third: TaskDocument = { ...first, path: "E:/repo/spec/tasks/task-3.md" };
    // 候補が複数なので引き継がない = 別タスクの memoria_task_id を奪わない。
    expect(await store.readOrMigrate(third)).toMatchObject({ memoria_task_id: null, status: "pending" });
    expect(await store.find({ repoPath: "E:/repo", taskPath: "spec/tasks/task.md" })).toMatchObject({ memoria_task_id: "1" });
  });
});

function task(legacy: Record<string, unknown>): TaskDocument {
  return {
    path: "E:/repo/spec/tasks/task.md", repoPath: "E:/repo", title: "Task", body: "# Task",
    frontmatter: { task: "task", project: "repo", kind: "実装", created: "2026-08-08", ...legacy },
  };
}
