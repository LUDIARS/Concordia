/** @implements spec/feature/shared-startup-context.md — deterministic push hook gate */
import { Hono } from "hono";
import { randomUUID } from "node:crypto";
import { z } from "zod";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { RevisorRepositoryAdmin } from "../pr/revisor-repository-client.js";
import { classifyWorkspaceCheckout, inspectImplementationRepo } from "../implementation-tools/repo-context.js";
import { selectProjectStartupWorkflow, type ProjectStartupWorkflow } from "../control/project-startup-workflow.js";
import { admitsSessionPushCheckout } from "../control/session-push-checkout-policy.js";
import { normalizeRepoOrigin } from "../pr/normalize.js";
import { PushWarningSchema, isWarningRemoteAllowed, type PushWarningPrompt, type PushWarningDecision } from "../control/push-warning.js";
import { requestDiscordPushWarning } from "../control/push-warning-dispatch.js";

export function sessionPushCheckRouter(deps: {
  sessions: SessionsRepo;
  revisor?: Pick<RevisorRepositoryAdmin, "listRepositories">;
  workspaceRoots: () => string[];
  requestWarning?: (prompt: PushWarningPrompt) => Promise<PushWarningDecision>;
  /**
   * 登録時に控えた新規プロジェクトを、最初に push が許可された時点で 1 回だけ本社へ通知する
   * (spec/feature/project-created-notify.md)。未注入なら通知しない。
   */
  notifyProjectPushed?: (repository: string) => Promise<void>;
}): Hono {
  const app = new Hono();
  app.post("/:id/push-check", async (c) => {
    const session = await deps.sessions.findSession(c.req.param("id"));
    if (!session || session.status !== "active") return c.json({ allowed: false, reason: "Active session required" });
    const parsed = z.object({ cwd: z.string().min(1).max(4096), push: z.unknown().optional() })
      .strict().safeParse(await c.req.json().catch(() => null));
    let allowed = false;
    let workflow: ProjectStartupWorkflow = "unknown";
    let reason = "Project workflow or checkout could not be verified";
    let repoOrigin = "";
    try {
      if (parsed.success && deps.revisor) {
        const repo = await inspectImplementationRepo(parsed.data.cwd);
        const norm = (path: string) => path.replace(/\\/g, "/").replace(/\/+$/, "").toLowerCase();
        if (norm(repo.repoPath) === norm(session.repo_path) && repo.branch === session.branch
          && normalizeRepoOrigin(repo.repoOrigin ?? "").toLowerCase() === normalizeRepoOrigin(session.repo_origin ?? "").toLowerCase()) {
          const scope = await classifyWorkspaceCheckout(parsed.data.cwd, repo.repoPath, deps.workspaceRoots());
          const currentWorkflow = scope === "workspace" || scope === "root-worktree"
            ? selectProjectStartupWorkflow(await deps.revisor.listRepositories(), repo.repoPath, repo.repoOrigin) : "unknown";
          if (admitsSessionPushCheckout(scope, currentWorkflow)) {
            repoOrigin = normalizeRepoOrigin(repo.repoOrigin ?? "");
            workflow = currentWorkflow;
            allowed = workflow === "github";
            reason = workflow === "revisor" ? "Revisor Workflow: submit a local PR through Cc; session push is blocked"
              : allowed ? "GitHub Workflow; existing Git hooks still apply" : "Project workflow is unknown; push blocked";
            const warning = PushWarningSchema.safeParse(parsed.data.push);
            const push = warning.success ? warning.data : null;
            if (workflow === "revisor" && push && isWarningRemoteAllowed(push.remoteUrl, repo.repoOrigin)) {
              const prompt = { sessionId: session.id, repoPath: repo.repoPath, branch: repo.branch, push };
              const requestId = randomUUID();
              await deps.sessions.appendEvent({ session_id: session.id, ts: Math.floor(Date.now() / 1000),
                kind: "push_warning_requested", payload: { requestId, ...prompt } });
              const decision = await (deps.requestWarning ?? requestDiscordPushWarning)(prompt);
              await deps.sessions.appendEvent({ session_id: session.id, ts: Math.floor(Date.now() / 1000),
                kind: "push_warning_decided", payload: { requestId, ...prompt, decision } });
              reason = `WARNING: ${decision}; push blocked`;
              if (decision === "approved") {
                // Human wait is an asynchronous boundary: never authorize a rebound/ended session.
                const current = await deps.sessions.findSession(session.id);
                const checkout = await inspectImplementationRepo(parsed.data.cwd);
                const roots = deps.workspaceRoots();
                const sameBinding = current?.status === "active" && current.branch === session.branch
                  && current.repo_path === session.repo_path && current.repo_origin === session.repo_origin
                  && checkout.repoPath === repo.repoPath && checkout.branch === repo.branch && checkout.repoOrigin === repo.repoOrigin;
                allowed = sameBinding && await classifyWorkspaceCheckout(parsed.data.cwd, checkout.repoPath, roots) === "workspace"
                  && selectProjectStartupWorkflow(await deps.revisor.listRepositories(), checkout.repoPath, checkout.repoOrigin) === "revisor";
                reason = allowed ? "WARNING approved for this push only; existing Git hooks still apply"
                  : "Repository/session policy changed during WARNING; push blocked";
              }
            }
          }
        }
      }
    } catch { /* Never turn an unavailable policy service into push permission. */ }
    await deps.sessions.appendEvent({ session_id: session.id, ts: Math.floor(Date.now() / 1000), kind: "push_hook_decision",
      payload: { allowed, reason, workflow } });
    // 通知は push の可否に影響させない。控えが無ければ何もしないので、既存リポでは走らない。
    if (allowed && repoOrigin) {
      await deps.notifyProjectPushed?.(repoOrigin).catch(() => { /* 配送失敗で push を止めない */ });
    }
    return c.json({ allowed, reason, workflow });
  });
  return app;
}
