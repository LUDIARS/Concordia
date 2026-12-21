/** @implements spec/feature/task-workflow-v3.md — Agent contract / Explicit migration */

import { Hono } from "hono";
import { describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { TaskflowStateStore } from "../taskflow/state-store.js";
import type { TaskCreateInput, TaskStore } from "../taskflow/store.js";
import type { TaskDocument } from "../taskflow/types.js";
import { registerActioTaskRoutes } from "./taskflow-actio.js";
import {
  generateSessionSecret,
  SESSION_SECRET_HASH_METADATA_KEY,
  SESSION_SECRET_HEADER,
  SESSION_SECRET_INVALID_ERROR,
} from "../personal-contract/session-secret.js";

const REPO = "E:/Document/Ars/Concordia";

function document(): TaskDocument {
  return {
    path: "actio:task-1", repoPath: REPO, title: "タイトル", body: "本文",
    frontmatter: { task: "task-1", project: "Concordia", kind: "実装", created: "2026-09-21", memory_links: ["mem-1"] },
    runtime: {
      status: "pending", subsidiary_id: null, source_session: null, assignee: null, owner: null,
      delegation_run_id: null, pr_number: null, memoria_task_id: null, actio_task_id: "task-1",
      memoria_registration_state: "idle",
    },
  };
}

async function fixture(
  override: Partial<TaskStore> = {},
  options: { metadata?: Record<string, unknown>; enforceSessionSecret?: () => boolean } = {},
) {
  const db = makeTestDb();
  const sessions = new SessionsRepo(testDbPort(db));
  await sessions.insertSession({
    id: "s1", provider: "claude-code", repo_path: REPO, repo_origin: null, branch: "main", host: "h",
    started_at: 1, last_seen_at: 1, transcript_path: null,
    metadata: JSON.stringify(options.metadata ?? { subsidiary_id: "sub-1" }),
  });
  const state = new TaskflowStateStore(testDbPort(db));
  // The real store registers the execution reference while building the document.
  const register = async (): Promise<TaskDocument> => {
    await state.registerActioReference(REPO, "actio:task-1", "task-1", null);
    return document();
  };
  const create = vi.fn(async (_input: TaskCreateInput) => register());
  const read = vi.fn(async (_repoPath: string, _reference: string, _subsidiaryId: string | null) => register());
  const app = new Hono();
  registerActioTaskRoutes(app, {
    store: { create, read, ...override } as unknown as TaskStore,
    sessions,
    state,
    enforceSessionSecret: options.enforceSessionSecret,
  });
  return { app, create, read, state };
}

const post = (app: Hono, path: string, body: unknown) =>
  app.request(path, { method: "POST", headers: { "content-type": "application/json" }, body: JSON.stringify(body) });

const CREATE = {
  session_id: "s1", request_id: "6f1d3a2e-0b3c-4f2d-9d5e-8a7c1b2e3f40",
  title: "タイトル", body: "本文", kind: "実装", memory_links: ["mem-1"],
};

describe("POST /tasks", () => {
  it("registers the task under the session's repository and organization", async () => {
    const { app, create, state } = await fixture();

    const response = await post(app, "/tasks", CREATE);

    expect(response.status).toBe(201);
    expect(await response.json()).toEqual({ reference: "actio:task-1", repo_path: REPO, status: "pending" });
    expect(create.mock.calls[0]![0]).toMatchObject({
      repoPath: REPO, subsidiaryId: "sub-1", title: "タイトル", body: "本文", kind: "実装", memoryLinks: ["mem-1"],
    });
    expect(create.mock.calls[0]![0].issuedBySessionId).toBe("s1");
    expect((await state.find({ repoPath: REPO, taskPath: "actio:task-1" }))?.source_session).toBeNull();
  });

  /** The same request ID must reach Actio unchanged so a retry deduplicates there. */
  it("derives the source identity from the session and the caller's request id", async () => {
    const { app, create } = await fixture();

    await post(app, "/tasks", CREATE);
    await post(app, "/tasks", CREATE);

    expect(create.mock.calls.map((call) => call[0].sourceRef))
      .toEqual([`session:s1:${CREATE.request_id}`, `session:s1:${CREATE.request_id}`]);
  });

  it("rejects a body that is not the documented contract", async () => {
    const { app, create } = await fixture();

    for (const body of [
      { ...CREATE, request_id: "not-a-uuid" },
      { ...CREATE, title: "  " },
      { ...CREATE, body: "" },
      { ...CREATE, due_at: "2026-09-22" },
      { ...CREATE, extra: 1 },
    ]) {
      const response = await post(app, "/tasks", body);
      expect(response.status).toBe(400);
      expect(await response.json()).toEqual({ error: "invalid_task_input" });
    }
    expect(create).not.toHaveBeenCalled();
  });

  it("reports an unknown session instead of guessing a repository", async () => {
    const { app } = await fixture();

    const response = await post(app, "/tasks", { ...CREATE, session_id: "missing" });

    expect(response.status).toBe(404);
    expect(await response.json()).toEqual({ error: "session_not_found" });
  });

  /** Without an Actio store there is no fallback body storage — the call fails. */
  it("fails explicitly when no Actio-backed store is configured", async () => {
    const { app } = await fixture({ create: undefined });

    expect((await post(app, "/tasks", CREATE)).status).toBe(503);
  });
});

describe("POST /tasks/import", () => {
  it("carries the source identity and the migrated status", async () => {
    const { app, create } = await fixture();

    const response = await post(app, "/tasks/import", {
      session_id: "s1", source: "memoria", source_id: "2816", status: "delegated",
      title: "タイトル", body: "本文",
    });

    expect(response.status).toBe(201);
    expect(create.mock.calls[0]![0]).toMatchObject({
      sourceRef: "import:memoria:2816", status: "delegated", kind: "実装",
    });
  });

  it("only accepts the declared migration sources and statuses", async () => {
    const { app } = await fixture();
    const base = { session_id: "s1", source_id: "1", title: "t", body: "b" };

    expect((await post(app, "/tasks/import", { ...base, source: "github", status: "pending" })).status).toBe(400);
    expect((await post(app, "/tasks/import", { ...base, source: "markdown", status: "waiting_human" })).status).toBe(400);
  });
});

describe("GET /tasks/content", () => {
  it("resolves the requesting session's repository before reading the task", async () => {
    const { app, read } = await fixture();

    const response = await app.request("/tasks/content?session_id=s1&reference=actio:task-1");

    expect(response.status).toBe(200);
    expect(await response.json()).toEqual({
      reference: "actio:task-1", title: "タイトル", body: "本文", memory_links: ["mem-1"], status: "pending",
      issued_by_session_id: null, working_session_id: null,
    });
    expect(read).toHaveBeenCalledWith(REPO, "actio:task-1", "sub-1");
  });

  it("requires both the session and the reference", async () => {
    const { app } = await fixture();

    expect((await app.request("/tasks/content?session_id=s1")).status).toBe(400);
    expect((await app.request("/tasks/content?reference=actio:task-1")).status).toBe(400);
    expect((await app.request("/tasks/content?session_id=missing&reference=actio:task-1")).status).toBe(404);
  });

  it("only blocks an article issued by the requesting session", async () => {
    const task = document();
    const blockArticle = vi.fn(async () => {});
    const { app } = await fixture({ read: async () => task, blockArticle });
    const request = () => app.request("/tasks/article-block", { method: "POST",
      headers: { "Content-Type": "application/json" }, body: JSON.stringify({ session_id: "s1", reference: task.path }) });
    expect((await request()).status).toBe(403);
    Object.assign(task.frontmatter, { issued_by_session_id: "s1", kind: "knowledge-article", actio_status: "in_progress" });
    expect((await request()).status).toBe(200);
    expect(blockArticle).toHaveBeenCalledWith(REPO, task.path, "sub-1");
  });

  it("enforces x-concordia-session-secret on task creation and mutation when enabled", async () => {
    const generated = generateSessionSecret();
    const wrong = generateSessionSecret().plaintext;
    let enforced = true;
    const task = document();
    Object.assign(task.frontmatter, { issued_by_session_id: "s1", kind: "knowledge-article", actio_status: "in_progress" });
    const blockArticle = vi.fn(async () => {});
    const { app, create } = await fixture(
      { read: async () => task, blockArticle },
      {
        metadata: { subsidiary_id: "sub-1", [SESSION_SECRET_HASH_METADATA_KEY]: generated.hash },
        enforceSessionSecret: () => enforced,
      },
    );

    // 強制 ON: 秘密無し・不一致は 403 session_secret_invalid
    const missingCreate = await post(app, "/tasks", CREATE);
    expect(missingCreate.status).toBe(403);
    expect(await missingCreate.json()).toEqual({ error: SESSION_SECRET_INVALID_ERROR });

    const wrongCreate = await app.request("/tasks", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: wrong },
      body: JSON.stringify(CREATE),
    });
    expect(wrongCreate.status).toBe(403);
    expect(await wrongCreate.json()).toEqual({ error: SESSION_SECRET_INVALID_ERROR });

    const missingImport = await post(app, "/tasks/import", {
      session_id: "s1", source: "memoria", source_id: "2816", status: "delegated",
      title: "タイトル", body: "本文",
    });
    expect(missingImport.status).toBe(403);

    const missingBlock = await post(app, "/tasks/article-block", { session_id: "s1", reference: task.path });
    expect(missingBlock.status).toBe(403);
    expect(create).not.toHaveBeenCalled();
    expect(blockArticle).not.toHaveBeenCalled();

    // 強制 ON: 秘密一致なら通る
    const okCreate = await app.request("/tasks", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: generated.plaintext },
      body: JSON.stringify(CREATE),
    });
    expect(okCreate.status).toBe(201);
    expect(create).toHaveBeenCalledOnce();

    const okBlock = await app.request("/tasks/article-block", {
      method: "POST",
      headers: { "content-type": "application/json", [SESSION_SECRET_HEADER]: generated.plaintext },
      body: JSON.stringify({ session_id: "s1", reference: task.path }),
    });
    expect(okBlock.status).toBe(200);
    expect(blockArticle).toHaveBeenCalledOnce();

    // 強制 OFF: 秘密無しでも従来どおり通る
    enforced = false;
    expect((await post(app, "/tasks", CREATE)).status).toBe(201);
  });
});
