/**
 * ナレッジフローの委託 run を閉じる (spec/feature/slack-knowledge-flow.md KF-8)。
 *
 * ナレッジフローの委託は依頼・入力・保存先・保存形式だけを渡し、 Cc への完了報告を求めない
 * (knowledge-article-templates.ts)。 そのため委託先 (grok など) は結果を保存した後も入力待ちで残り、
 * run が running のまま委託の実行枠を塞ぐ。
 * 結果を受け入れるかはワーカーが判断するので、 受け入れた段階の request_key をワーカーがここへ送り、
 * Cc が run を completed で閉じて子セッションのプロセスを止める。 run の状態の正本は Cc のまま。
 */

import { Hono } from "hono";
import { z } from "zod";
import type { DelegationRunRow } from "../db/delegation-repo.js";
import { isKnowledgeArticleCallName } from "../delegation/knowledge-article-templates.js";
import { requestKeyRunId } from "../delegation/request-key.js";
import { emitDelegationRunChanged } from "../delegation/run-events.js";
import type { CompletedSessionStopResult } from "../control/session-end-process.js";

/** 委託先が動いている (実行枠を使っている) run の状態。 */
const ACTIVE_STATUSES: ReadonlySet<string> = new Set(["launching", "spawned", "running"]);

export interface KnowledgeFlowRunDeps {
  findRun(id: string): DelegationRunRow | null;
  completeRun(id: string): DelegationRunRow | null;
  /** 子セッションの metadata (Lictor / agent-client の PID を持つ)。 セッションが無ければ undefined。 */
  childMetadata(sessionId: string): string | null | undefined;
  stopProcesses(metadata: string | null): Promise<CompletedSessionStopResult>;
  emitChanged?: (run: DelegationRunRow) => void;
}

const Complete = z.object({ request_key: z.string().trim().min(1).max(512) }).strict();

export function knowledgeFlowRunsRouter(deps: KnowledgeFlowRunDeps): Hono {
  const app = new Hono();
  /** 受け入れた段階の run を閉じる。 同じキーを何度送っても結果は変わらない。 */
  app.post("/runs/complete", async (c) => {
    const input = Complete.safeParse(await c.req.json().catch(() => null));
    if (!input.success) return c.json({ error: "invalid_request_key" }, 400);
    const run = deps.findRun(requestKeyRunId(input.data.request_key));
    if (!run) return c.json({ ok: true, closed: false, reason: "not_found" });
    if (!isKnowledgeArticleCallName(run.call_name)) return c.json({ error: "scope_mismatch" }, 403);
    if (!ACTIVE_STATUSES.has(run.status)) return c.json({ ok: true, closed: false, reason: "not_active", status: run.status });
    const closed = deps.completeRun(run.id);
    if (closed) (deps.emitChanged ?? emitDelegationRunChanged)(closed);
    const metadata = run.child_session_id ? deps.childMetadata(run.child_session_id) : undefined;
    const stop = metadata === undefined ? null : await deps.stopProcesses(metadata);
    return c.json({ ok: true, closed: true, status: closed?.status ?? null,
      stopped: stop?.stopped ?? [], stop_failed: stop?.failed ?? [] });
  });
  return app;
}
