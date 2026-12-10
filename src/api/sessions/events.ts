import type { Hono } from "hono";
import type { ProcessManager } from "../../processes/manager.js";
import type { ProviderName, SessionStatus } from "../../shared/types.js";
import type { SessionsApiDeps } from "./deps.js";
import { eventBus, runCompaction, makeCompactionIO, collectRecentContext, generateHandoff, runClaude, resolveLictorTarget, fetchFromLictor, spawnSession, claimPendingDelegationSpawn, recordPendingRelictor, claimPendingRelictor, runSessionEndFlow, stopSessionByLictorPid, isPidAlive, parseLictorPid, parseAgentClientPid, emitAutoSessionEndInject, pickSessionEndInjectText, AUTO_SESSION_END_INJECT_SOURCE, lastHumanRequester, prefixRequesterTag, parseGoalInput, readGoalFromMetadata, mergeGoalIntoMetadata, buildCollaborationContextPacket, parseInjectSource, log, PROMPT_LOG_PREVIEW_CHARS, FORCE_EXIT_GRACE_MS, RELICTOR_INJECT_SOURCE, RELICTOR_REINJECT_HEADER, StartSchema, PatchSchema, EventSchema, InjectSchema, GoalSchema, TranscriptFrameSchema, PermissionRequestSchema, PermissionResponseSchema, TitleSuggestionSchema, TitleSetSchema, PendingQuestionSchema, AnswerQuestionSchema, ForkSchema, toSpawnProvider, buildAdvisory, serializeSession, syntheticPurgedSession, proxyGet, nowSec, reviveIfLost, logInactiveTranscriptPost, safeParse, parseMeta } from "./runtime.js";
import {
  EXPLICIT_WORKING_BRANCH_METADATA_KEY,
  isCastraSessionBinding,
  readExplicitWorkingBranch,
} from "../../control/session-work-policy.js";
import { applyPromptTitle } from "./prompt-title-summarizer.js";
import { applySessionPlanEvent } from "./session-plan-event.js";
import { applyLictorInjectNoticeEvent } from "./lictor-inject-notice-event.js";
import { SESSION_PLAN_EVENT_KIND } from "../../session-plan/plan-state.js";

export function registerEventsRoutes(app: Hono, deps: SessionsApiDeps): void {
  app.get("/:id/tasks", async (c) => {
    const id = c.req.param("id");
    if (!await deps.repo.findSession(id)) return c.json({ error: "not_found" }, 404);
    const items = await deps.sessionTaskRecords.listBySession(id);
    const remaining = items.filter((t) => t.status !== "completed");
    const completed = items.filter((t) => t.completed_at !== null);
    const counts = await deps.sessionTaskRecords.countBySessionStatus(id);
    return c.json({ items, remaining, completed, counts });
  });

app.get("/:id/pending-tasks", async (c) => {
    const id = c.req.param("id");
    const session = await deps.repo.findSession(id);
    if (!session) return c.json({ error: "not_found" }, 404);
    // Lictor はこの endpoint を短間隔でポーリングするので、通常の /event 投稿が
    // 途絶えている無入力中セッションでも heartbeat が更新される (= 誤って lost 判定
    // されない) ようにここでも updateHeartbeat する。
    if (session.status === "active") await deps.repo.updateHeartbeat(id, nowSec());
    const list = await deps.tasks.pull(id, 20);
    return c.json({
      tasks: list.map((t) => ({
        id: t.id,
        kind: t.kind,
        payload: safeParse(t.payload),
        created_at: t.created_at,
        delivered_at: t.delivered_at,
      })),
    });
  });

app.post("/:id/event", async (c) => {
    const id = c.req.param("id");
    const session = await deps.repo.findSession(id);
    if (!session) return c.json({ error: "not_found" }, 404);
    const body = await c.req.json().catch(() => null);
    const parsed = EventSchema.safeParse(body);
    if (!parsed.success) return c.json({ error: parsed.error.message }, 400);
    const ts = parsed.data.ts ?? nowSec();
    await deps.repo.appendEvent({
      session_id: id,
      ts,
      kind: parsed.data.kind,
      payload: parsed.data.payload ?? {},
    });
    await deps.repo.updateHeartbeat(id, ts);
    await reviveIfLost(deps.repo, session, ts);
    if (parsed.data.kind === "lictor.task.changed") {
      const payload = parsed.data.payload ?? {};
      const source = payload.source;
      const reportedBranch = payload.branch;
      const workspaceRoots = deps.resolveWorkspaceRoots?.() ?? [];
      if (source === "explicit" && typeof reportedBranch === "string" && reportedBranch.trim()) {
        await deps.repo.mergeMetadata(id, { [EXPLICIT_WORKING_BRANCH_METADATA_KEY]: reportedBranch.trim() });
      }
      if (source === "auto" && isCastraSessionBinding({
        repoPath: session.repo_path,
        targetProject: session.target_project,
        metadata: session.metadata,
      }, workspaceRoots)) {
        const explicitBranch = readExplicitWorkingBranch(session.metadata);
        if (explicitBranch && session.branch !== explicitBranch) {
          await deps.repo.patchSession(id, { branch: explicitBranch });
          eventBus.emit({ type: "session.event", session_id: id, kind: "branch_changed", ts });
        }
      }
    }
    // prompt event は「いま何してるか」の最有力 signal。 制御注入を除いた人の指示だけを
      // 文脈を確認できた要約だけ反映し、失敗時は既存タイトルを保つ (SPEC-SESSION-PROMPT-TITLE)。
    if (parsed.data.kind === "prompt") {
      const summary = (parsed.data.payload as { summary?: unknown } | undefined)?.summary;
      if (typeof summary === "string") {
        await applyPromptTitle({
          sessionId: id,
          text: summary,
          store: deps.repo,
          summarize: deps.summarizePromptTitle,
          onSummarized: (sessionId) => eventBus.emit({ type: "session.event", session_id: sessionId, kind: "prompt_title_summarized", ts: nowSec() }),
        });
      }
    }
    // task_update event は TodoWrite の状態遷移. session_task_records へ
    // upsert して残作業 / 完了 / 担当者 を per-task で記録.
    if (parsed.data.kind === "task_update") {
      const todos = (parsed.data.payload as { todos?: unknown } | undefined)?.todos;
      if (Array.isArray(todos)) {
        await deps.sessionTaskRecords.applyTaskUpdate({
          session_id: id,
          todos: todos as Array<{ content?: unknown; activeForm?: unknown; status?: unknown }>,
          nowSec: ts,
        });
      }
    }
    // セッションのプラン更新 (デスクトップの Claude アプリの hook・agy の CLI が届ける)。 状態を保存する。
    // Discord へは出さず、変わった更新は progress_status イベントを足す。WebUI がその JSON を読む。
    let plan: Awaited<ReturnType<typeof applySessionPlanEvent>> | undefined;
    if (parsed.data.kind === SESSION_PLAN_EVENT_KIND) {
      plan = await applySessionPlanEvent({
        repo: deps.repo,
        sessionTaskRecords: deps.sessionTaskRecords,
        chat: deps.chat,
        announce: (message) => eventBus.emit({
          type: "chat.posted", message_id: message.id, channel: message.channel, session_id: message.session_id,
          author_label: message.author_label, ts: message.ts, is_actionable: false,
        }),
      }, session, parsed.data.payload ?? {}, ts);
    }
    // Lictor の inject 不達・起動保留はスレッドへ短く知らせる (spec/feature/lictor-inject-notice.md)。
    // 通知の失敗で event の記録 (送り手への ok) を落とさない。
    try {
      await applyLictorInjectNoticeEvent({
        repo: deps.repo,
        chat: deps.chat,
        announce: (message) => eventBus.emit({
          type: "chat.posted", message_id: message.id, channel: message.channel, session_id: message.session_id,
          author_label: message.author_label, ts: message.ts, is_actionable: false,
        }),
      }, id, parsed.data.kind, parsed.data.payload ?? {}, ts);
    } catch (error) {
      log.warn(`lictor inject notice failed session=${id}: ${(error as Error).message}`);
    }
    // 起動時の依頼文に関する喪失・引数渡しの失敗は、 配送の監視へ渡す (spec/feature/launch-brief-delivery.md §2)。
    try {
      await deps.launchBrief?.onEvent(id, parsed.data.kind, parsed.data.payload ?? {});
    } catch (error) {
      log.warn(`launch brief event handling failed session=${id}: ${(error as Error).message}`);
    }
    eventBus.emit({ type: "session.event", session_id: id, kind: parsed.data.kind, ts });
    return c.json(plan === undefined ? { ok: true } : { ok: true, plan });
  });
}
