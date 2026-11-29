import { describe, expect, it, vi } from "vitest";
import { knowledgeFlowTasksRouter } from "../api/knowledge-flow-tasks.js";
import type { TaskStore } from "../taskflow/store.js";
import type { TaskDocument } from "../taskflow/types.js";

const repoPath = "/workspace/Concordia";
const articleTask: TaskDocument = {
  path: "actio:article-42",
  repoPath,
  title: "Article 42",
  frontmatter: {
    task: "Article 42",
    project: "Concordia",
    kind: "knowledge-article",
    created: "2026-11-29",
    actio_status: "open",
  },
  body: "",
};

function setup() {
  const store = {
    create: vi.fn(async () => articleTask),
    read: vi.fn(async () => articleTask),
    updateStatus: vi.fn(),
    blockArticle: vi.fn(),
    scan: vi.fn(),
    findForProject: vi.fn(),
    findByRelativePath: vi.fn(),
    relativePath: vi.fn(),
    writeRemainingTasks: vi.fn(),
  } satisfies TaskStore;
  return { app: knowledgeFlowTasksRouter({ store, repoPath: () => repoPath }), store };
}

describe("knowledge-flow task checkout (KF-8)", () => {
  it("returns the configured checkout when ensuring an article task", async () => {
    const { app, store } = setup();
    const response = await app.request("/articles/42/task", {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ url: "https://example.test/article", source: "Slack" }),
    });

    expect(response.status).toBe(201);
    expect(await response.json()).toEqual({ reference: articleTask.path, actio_status: "open", repo_path: repoPath });
    expect(store.create).toHaveBeenCalledWith(expect.objectContaining({ repoPath, sourceRef: "knowledge-flow:article:42" }));
  });

  it("returns the configured checkout when reading article task status", async () => {
    const { app, store } = setup();
    const response = await app.request(`/tasks/status?${new URLSearchParams({ reference: articleTask.path })}`);

    expect(response.status).toBe(200);
    expect(await response.json()).toEqual({ reference: articleTask.path, actio_status: "open", repo_path: repoPath });
    expect(store.read).toHaveBeenCalledWith(repoPath, articleTask.path, null);
  });
});
