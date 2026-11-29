/**
 * ナレッジフローの記事 task (spec/feature/slack-knowledge-flow.md KF-8)。
 *
 * 記事の Actio task は Cc が Concordia プロジェクトに作り、状態の正本は Actio に置く。
 * ワーカーは運用セッションを持たず、 記事番号でここを呼ぶだけにする。
 * - 作成は記事番号から決まる sourceRef で冪等 (Actio が同じ task を返す)
 * - 状態はワーカーの表に写さない。 ワーカーは毎回ここで読む
 */

import { Hono } from "hono";
import { z } from "zod";
import type { TaskStore } from "../taskflow/store.js";

export const KNOWLEDGE_ARTICLE_KIND = "knowledge-article";

export interface KnowledgeFlowTaskDeps {
  store: TaskStore;
  /** 記事 task を置くプロジェクトの checkout (Concordia)。 未登録なら null。 */
  repoPath: () => string | null;
}

const Ensure = z.object({ url: z.string().url().max(4000), source: z.enum(["Slack", "Discord"]) }).strict();
const State = z.object({ reference: z.string().startsWith("actio:"), status: z.enum(["pending", "delegated", "done", "blocked"]) }).strict();
const Reference = z.object({ reference: z.string().startsWith("actio:") }).strict();

/** Actio 側の状態 (open / delegated / in_progress / blocked / done など)。 */
function actioStatus(value: unknown): string | null {
  return typeof value === "string" ? value : null;
}

export function knowledgeFlowTasksRouter(deps: KnowledgeFlowTaskDeps): Hono {
  const app = new Hono();
  const repo = () => {
    const path = deps.repoPath();
    if (!path || !deps.store.create || !deps.store.read || !deps.store.updateStatus || !deps.store.blockArticle) return null;
    return path;
  };
  /** 記事の task を返す。 無ければ作る。 */
  app.post("/articles/:id/task", async (c) => {
    const id = Number(c.req.param("id"));
    const input = Ensure.safeParse(await c.req.json().catch(() => null));
    const path = repo();
    if (!Number.isSafeInteger(id) || id <= 0 || !input.success) return c.json({ error: "invalid_article" }, 400);
    if (!path) return c.json({ error: "article_task_unavailable" }, 503);
    const task = await deps.store.create!({
      repoPath: path, subsidiaryId: null, sourceRef: `knowledge-flow:article:${id}`, reuseExisting: true,
      title: "記事 #" + id, body: `指定${input.data.source}チャンネルの公開記事を審査する。対象 ${input.data.url}`,
      kind: KNOWLEDGE_ARTICLE_KIND, memoryLinks: [],
    });
    return c.json({ reference: task.path, actio_status: actioStatus(task.frontmatter.actio_status), repo_path: path }, 201);
  });
  app.get("/tasks/status", async (c) => {
    const input = Reference.safeParse({ reference: c.req.query("reference") });
    const path = repo();
    if (!input.success) return c.json({ error: "invalid_reference" }, 400);
    if (!path) return c.json({ error: "article_task_unavailable" }, 503);
    const task = await deps.store.read!(path, input.data.reference, null);
    if (task.frontmatter.kind !== KNOWLEDGE_ARTICLE_KIND) return c.json({ error: "scope_mismatch" }, 403);
    return c.json({ reference: task.path, actio_status: actioStatus(task.frontmatter.actio_status), repo_path: path });
  });
  app.patch("/tasks/state", async (c) => {
    const input = State.safeParse(await c.req.json().catch(() => null));
    const path = repo();
    if (!input.success) return c.json({ error: "invalid_state" }, 400);
    if (!path) return c.json({ error: "article_task_unavailable" }, 503);
    const task = await deps.store.read!(path, input.data.reference, null);
    if (task.frontmatter.kind !== KNOWLEDGE_ARTICLE_KIND) return c.json({ error: "scope_mismatch" }, 403);
    if (input.data.status === "blocked") await deps.store.blockArticle!(path, input.data.reference, null);
    else await deps.store.updateStatus!(path, input.data.reference, input.data.status, null);
    return c.json({ ok: true });
  });
  return app;
}
