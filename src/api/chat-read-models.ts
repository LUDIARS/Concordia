import type { ChatRepo, ChatMessageRow } from "../db/chat-repo.js";
import type { SessionMessagesRepo } from "../db/session-messages-repo.js";
import { readMonitorProgress } from "../platform/monitor-progress.js";
import { readGoalAndGoStatus } from "../control/goal-and-go.js";
import { readHumanWait } from "../control/human-wait.js";
import { readSessionWorkPhase } from "../work/session-work-phase.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { SessionTaskRecordsRepo } from "../db/session-task-records-repo.js";
import type { TasksRepo } from "../db/tasks-repo.js";
import type { PrRecordsRepo } from "../db/pr-records-repo.js";
import type { DelegationRepo } from "../db/delegation-repo.js";
import { estimateContextTokens, formatContextBadge } from "../cost/context-estimate.js";
import { readGoalFromMetadata, formatGoalBadge } from "../control/goal.js";
import { firstHumanRequester, lastHumanRequester } from "../control/requester.js";
import { fetchSessionCacheStats } from "../anatomia/cache-stats-client.js";
import { probeProjectSufficiency } from "../harness/data-sufficiency.js";
import { formatAuthorName } from "../platform/formatter.js";
import { buildPrQueue } from "../pr/queue.js";
import { renderPrQueueMarkdown } from "../pr/render.js";
import { projectDelegatedChildRun } from "../delegation/status-card-projection.js";
import type { EscalationRepo } from "../db/escalation-repo.js";
import type { ChatReadModel, ChatMessageMetadata, ChatMessageRelay, MonitorSnapshot, PrQueueSnapshot, SessionCardState, SessionRelayState, SessionStatusSnapshot, SlackSessionIndexEntry, WorkflowTargetSnapshot } from "../platform/chat-read-model.js";

const PR_QUEUE_CONTENT_LIMIT = 2000;

export interface ChatReadModelDeps {
  sessionMessages?: Pick<SessionMessagesRepo, "list">;
  chatRepo: ChatRepo;
  sessionsRepo: SessionsRepo;
  sessionTaskRecordsRepo: SessionTaskRecordsRepo;
  tasksRepo: TasksRepo;
  /** エスカレーション中の宣言を状態カードへ出すための読み口。 未注入なら非表示。 */
  escalationsRepo?: EscalationRepo;
  prRecordsRepo: PrRecordsRepo;
  delegationRepo: Pick<DelegationRepo, "findRun" | "listRunsByParentSession">;
  hasPendingQuestion?: (sessionId: string) => Promise<boolean>;
}

export function makeChatReadModel(deps: ChatReadModelDeps): ChatReadModel {
  const workflowTarget = async (row: ChatMessageRow | null): Promise<WorkflowTargetSnapshot | null> => {
    if (!row) return null;
    let repoPath: string | null = null;
    let sessionActive = false;
    if (row.session_id) {
      const session = await deps.sessionsRepo.findSession(row.session_id);
      repoPath = session?.repo_path ?? null;
      sessionActive = session?.status === "active";
    }
    return {
      id: row.id,
      text: row.text,
      authorLabel: row.author_label,
      sessionId: row.session_id,
      repoPath,
      sessionActive,
    };
  };

  return {
    async getChatMessage(messageId) {
      return toChatRelay(await deps.chatRepo.findById(messageId));
    },
    async getWorkflowTarget(chatId) {
      return workflowTarget(await deps.chatRepo.findById(chatId));
    },
    async getLatestWorkflowTargetForSession(sessionId) {
      return workflowTarget(await deps.chatRepo.latestForSession(sessionId));
    },
    async getLatestWorkflowTargetForChannel(channel) {
      return workflowTarget((await deps.chatRepo.list({ channel: channel as never, limit: 1 }))[0] ?? null);
    },
    getSessionRelayState(sessionId) {
      return readSessionRelay(sessionId, deps.sessionsRepo, deps.delegationRepo);
    },
    async getConfluxSlackChannel(sessionId) {
      const meta = readSessionMeta((await deps.sessionsRepo.findSession(sessionId))?.metadata ?? null);
      const channel = meta.conflux_slack_channel_id;
      return typeof channel === "string" && /^[CG][A-Z0-9]{5,31}$/.test(channel) ? channel : null;
    },
    async getSessionCardState(sessionId, status, poem) {
      const state = await readSessionRelay(sessionId, deps.sessionsRepo, deps.delegationRepo);
      if (!state) return null;
      return {
        who: formatAuthorName(null, state.roleLabel),
        emoji: state.delegationEmoji,
        provider: state.provider,
        model: state.model,
        effortLevel: state.effortLevel,
        currentTask: state.currentTask,
        shortId: sessionId.slice(0, 8),
        status,
        poem: poem ?? null,
      } satisfies SessionCardState;
    },
    async getEndedSessionPoem(sessionId) {
      const report = await deps.sessionsRepo.findReport(sessionId);
      return extractMonologue(report?.summary_md);
    },
    async listSlackSessionIndex() {
      return Promise.all((await deps.sessionsRepo.listSessions({})).map(async (session) => {
        const state = await readSessionRelay(session.id, deps.sessionsRepo, deps.delegationRepo);
        return {
          sessionId: session.id,
          provider: session.provider,
          status: session.status,
          currentTask: session.current_task,
          roleLabel: state?.roleLabel ?? null,
          updatedAt: session.last_seen_at,
          waiting: (await deps.hasPendingQuestion?.(session.id)) ?? false,
        } satisfies SlackSessionIndexEntry;
      }));
    },
    async getSessionStatusSnapshot(sessionId, sessionChannelId) {
      const session = await deps.sessionsRepo.findSession(sessionId);
      if (!session) return null;
      const state = await readSessionRelay(sessionId, deps.sessionsRepo, deps.delegationRepo);
      if (!state) return null;
      const taskRows = await deps.sessionTaskRecordsRepo.listBySession(sessionId);
      const openTasks = taskRows.filter((t) => t.status !== "completed");
      const recent = await deps.sessionsRepo.recentEvents(sessionId, 1);
      const lastEventTsSec = recent.length > 0 ? recent[0].ts : null;
      const ageSec = lastEventTsSec === null ? null : Math.floor(Date.now() / 1000) - lastEventTsSec;
      const cache = await fetchSessionCacheStats(sessionId).catch(() => null);
      const sufficiency = await probeProjectSufficiency(session.target_project ?? session.repo_path).catch(() => null);
      const ctx = await estimateContextTokens(session);
      const requester = lastHumanRequester(await deps.sessionsRepo.recentEvents(sessionId, 100));
      return {
        sessionId,
        provider: session.provider,
        model: state.model,
        effortLevel: state.effortLevel,
        fastMode: state.fastMode,
        branch: state.branch,
        repoPath: state.repoPath,
        targetProject: session.target_project,
        currentTask: session.current_task,
        status: session.status,
        ageSec,
        workPhase: readSessionWorkPhase(session),
        roleLabel: state.roleLabel,
        sessionChannelId,
        inProgress: openTasks
          .filter((t) => t.status === "in_progress")
          .map((t) => ({ active_form: t.active_form, task_text: t.task_text })),
        pending: openTasks
          .filter((t) => t.status === "pending")
          .map((t) => ({ task_text: t.task_text })),
        doneCount: taskRows.filter((t) => t.status === "completed").length,
        concordiaPending: await deps.tasksRepo.countUndeliveredForSession(sessionId),
        delegatedChildren: (await deps.delegationRepo.listRunsByParentSession(sessionId, 8))
          .map(projectDelegatedChildRun),
        cache,
        sufficiency,
        contextBadge: formatContextBadge(ctx),
        contextPct: ctx?.pct ?? null,
        goalBadge: formatGoalBadge(readGoalFromMetadata(session.metadata)),
        escalation: await readEscalationStatus(deps, session),
        contextWarningRequesterUserId: requester?.platform === "discord" ? requester.userId : null,
      } satisfies SessionStatusSnapshot;
    },
    async getSessionPromptEvent(sessionId) {
      const state = await readSessionRelay(sessionId, deps.sessionsRepo, deps.delegationRepo);
      if (!state) return null;
      const latest = (await deps.sessionsRepo.recentEvents(sessionId, 1))[0];
      const payload = readObject(latest?.payload);
      const text = typeof payload.summary === "string" ? payload.summary.trim() : "";
      const source = typeof payload.source === "string" ? payload.source : "";
      if (!text) return null;
      return { sessionId, provider: state.provider, status: state.status, text, source };
    },
    async getSessionTitleEvent(sessionId) {
      const state = await readSessionRelay(sessionId, deps.sessionsRepo, deps.delegationRepo);
      if (!state) return null;
      const latest = (await deps.sessionsRepo.recentEvents(sessionId, 1))[0];
      const payload = readObject(latest?.payload);
      const title = typeof payload.text === "string" ? payload.text : "";
      const source = typeof payload.source === "string" ? payload.source : null;
      if (!title) return null;
      return { sessionId, provider: state.provider, status: state.status, title, source };
    },
    async getMonitorSnapshot(options) {
      const active: Awaited<ReturnType<SessionsRepo["listSessions"]>> = [];
      for (const session of await deps.sessionsRepo.listSessions({ status: "active" })) {
        if (sessionOwnedBy(session.metadata, options.subsidiaryId ?? null)
          && ((await options.canShowSession?.(session.id)) ?? false)) active.push(session);
      }
      // 組織別・チャンネル別のコスト行はモニターに載せない。 残量・費用は Discord/Slack に投稿せず、
      // Concordia の WebUI で見る (neco 決定 2026-12-06)。
      const recentMessages = new Map<string, Awaited<ReturnType<SessionMessagesRepo["list"]>>>();
      const pendingQuestion = new Set<string>();
      const channels = new Map<string, string | null>();
      for (const session of active) {
        channels.set(session.id, await options.channelForSession(session.id));
        if (deps.sessionMessages && channels.get(session.id)) {
          recentMessages.set(session.id, await deps.sessionMessages.list(session.id, { limit: 50 }));
        }
        if (await deps.hasPendingQuestion?.(session.id)) pendingQuestion.add(session.id);
      }
      return {
        sessions: active.flatMap(session => {
          const channelId = channels.get(session.id) ?? null;
          if (!channelId) return [];
          const message = recentMessages.get(session.id)?.slice().reverse()
            .find(row => row.author_type === "assistant" && row.content.includes("```cc-progress"));
          const go = readGoalAndGoStatus(session.metadata);
          const waiting = readHumanWait(session.metadata) || pendingQuestion.has(session.id);
          return [{ channelId, task: session.current_task,
            progress: message ? readMonitorProgress(message.content, session.current_task, Date.now()) : null,
            goalAndGo: `${!go.enabled ? "OFF" : go.stopped_reason ? `上限停止 (${go.stopped_reason})` : "ON"}${waiting ? " · 回答待ち" : ""}` }];
        }),
        generatedAt: Math.floor(Date.now() / 1000),
        activeCount: active.length,
      } satisfies MonitorSnapshot;
    },
    async getPrQueueSnapshot(options) {
      const queue = await buildPrQueue(deps.prRecordsRepo);
      // 描画は同期のまま、 作成者のチャンネルだけ先に引く。
      const channels = new Map<string, string | null>();
      for (const row of [...queue.queue, ...queue.grouped.merged_recent]) {
        if (row.author_session_id && !channels.has(row.author_session_id)) {
          channels.set(row.author_session_id, await options.channelForSession(row.author_session_id));
        }
      }
      const body = renderPrQueueMarkdown(queue, {
        mentionFor: (row) => row.author_session_id ? mentionFor(channels.get(row.author_session_id) ?? null) : null,
      });
      return { content: truncateForDiscord(body) } satisfies PrQueueSnapshot;
    },
    // コストの掲示用 snapshot (旧 getCostSnapshot) は撤去した。 残量・費用は Discord/Slack に投稿せず、
    // Concordia の WebUI で見る (neco 決定 2026-12-06)。
    async isSessionActive(sessionId) {
      return (await readSessionRelay(sessionId, deps.sessionsRepo, deps.delegationRepo))?.status === "active";
    },
    async isCodexSession(sessionId) {
      return (await readSessionRelay(sessionId, deps.sessionsRepo, deps.delegationRepo))?.provider === "codex-cli";
    },
    async getSessionStarter(sessionId) {
      return firstHumanRequester(await deps.sessionsRepo.eventsByKind(sessionId, "inject"));
    },
  };
}

/**
 * セッション表示に必要な値を DB から投影する。factory のクロージャに閉じ込めず、
 * 依存を引数として明示して各 read model 操作の参照境界を一定に保つ。
 */
async function readSessionRelay(
  sessionId: string,
  sessionsRepo: SessionsRepo,
  delegationRepo: Pick<DelegationRepo, "findRun">,
): Promise<SessionRelayState | null> {
  const session = await sessionsRepo.findSession(sessionId);
  if (!session) return null;
  const meta = readSessionMeta(session.metadata);
  const delegationRunId = stringOrNull(meta.delegation_run_id);
  const delegationRun = delegationRunId ? await delegationRepo.findRun(delegationRunId) : null;
  const workingRepoPath = session.target_project ?? session.repo_path;
  return {
    sessionId,
    provider: session.provider,
    repoPath: workingRepoPath,
    activeRepos: readActiveRepos(session.active_repos, workingRepoPath),
    targetProject: session.target_project,
    branch: session.branch ?? delegationRun?.spawn_branch ?? null,
    status: session.status,
    currentTask: session.current_task,
    roleLabel: stringOrNull(meta.role_label),
    delegationEmoji: stringOrNull(meta.delegation_emoji),
    delegationRunId,
    delegationParentSessionId: stringOrNull(meta.delegation_parent_session_id),
    // Runtime model review records the current setting in session metadata. It
    // must override the immutable launch-time delegation run so status cards do
    // not keep showing the value that was replaced after a task change.
    model: stringOrNull(meta.model) ?? delegationRun?.effective_model ?? null,
    effortLevel: stringOrNull(meta.effort) ?? delegationRun?.effort_level ?? null,
    fastMode: delegationRun ? delegationRun.fast_mode === 1 : booleanOrNull(meta.fast_mode),
    subsidiaryId: stringOrNull(meta.subsidiary_id),
    requesterDiscordUserId: stringOrNull(meta.discord_requester_user_id),
    startupInjectText: stringOrNull(meta.discord_startup_inject),
    startupContextPosted: meta.discord_startup_context_posted === true,
    startupTaskText: stringOrNull(meta.discord_startup_task),
    taskPosted: meta.discord_task_posted === true,
    taskPinned: meta.discord_task_pinned === true,
    stagedInjection: delegationRun ? delegationRun.staged_injection === 1 : false,
    stagedFollowupDelivered: delegationRun ? delegationRun.staged_followup_at != null : false,
    sourceDiscordGuildId: stringOrNull(meta.discord_source_guild_id),
    sourceDiscordChannelId: stringOrNull(meta.discord_source_channel_id),
    endedAt: session.ended_at ?? null,
    webhookName: stringOrNull(meta.discord_webhook_name),
    webhookAvatarUrl: stringOrNull(meta.discord_webhook_avatar_url),
  };
}

function toChatRelay(row: ChatMessageRow | null): ChatMessageRelay | null {
  if (!row) return null;
  return {
    id: row.id,
    channel: row.channel,
    sessionId: row.session_id,
    authorLabel: row.author_label,
    text: row.text,
    metadata: readChatMeta(row.metadata),
  };
}

function readSessionMeta(raw: string | null | undefined): Record<string, unknown> {
  return readObject(raw);
}

function readChatMeta(raw: string | null | undefined): ChatMessageMetadata {
  const parsed = readObject(raw);
  const attachmentPaths = Array.isArray(parsed.attachment_paths)
    ? parsed.attachment_paths.filter((v): v is string => typeof v === "string")
    : undefined;
  return {
    source: stringOrUndefined(parsed.source),
    discord_user_id: stringOrUndefined(parsed.discord_user_id),
    discord_message_id: stringOrUndefined(parsed.discord_message_id),
    discord_channel_id: stringOrUndefined(parsed.discord_channel_id),
    slack_user_id: stringOrUndefined(parsed.slack_user_id),
    scope: stringOrUndefined(parsed.scope),
    webhook_username: stringOrUndefined(parsed.webhook_username),
    webhook_avatar_url: stringOrUndefined(parsed.webhook_avatar_url),
    patrol_discord_channel_id: stringOrUndefined(parsed.patrol_discord_channel_id),
    ...(attachmentPaths ? { attachment_paths: attachmentPaths } : {}),
  };
}

function readObject(raw: string | null | undefined): Record<string, unknown> {
  if (!raw) return {};
  try {
    const parsed = JSON.parse(raw) as unknown;
    if (parsed && typeof parsed === "object" && !Array.isArray(parsed)) {
      return parsed as Record<string, unknown>;
    }
  } catch {
    return {};
  }
  return {};
}

function stringOrNull(value: unknown): string | null {
  return typeof value === "string" && value !== "" ? value : null;
}

function readActiveRepos(raw: string | undefined, fallback: string): string[] {
  try {
    const parsed = JSON.parse(raw ?? "[]") as unknown;
    const repos = Array.isArray(parsed) ? parsed.filter((value): value is string => typeof value === "string" && value.trim() !== "") : [];
    return repos.length > 0 ? repos : [fallback];
  } catch {
    return [fallback];
  }
}

function booleanOrNull(value: unknown): boolean | null {
  return typeof value === "boolean" ? value : null;
}

function stringOrUndefined(value: unknown): string | undefined {
  return typeof value === "string" ? value : undefined;
}

function sessionOwnedBy(metadata: string | null, subsidiaryId: string | null): boolean {
  const sid = stringOrNull(readSessionMeta(metadata).subsidiary_id);
  return subsidiaryId ? sid === subsidiaryId : !sid;
}

function mentionFor(channelId: string | null): string | null {
  return channelId ? `<#${channelId}>` : null;
}

function truncateForDiscord(text: string, limit = PR_QUEUE_CONTENT_LIMIT): string {
  if (text.length <= limit) return text;
  const marker = "\n...(truncated)";
  const budget = limit - marker.length;
  const head = text.slice(0, budget);
  const lastNl = head.lastIndexOf("\n");
  const body = lastNl > budget * 0.5 ? head.slice(0, lastNl) : head;
  return body + marker;
}

function extractMonologue(summaryMd: string | null | undefined): string | null {
  if (!summaryMd) return null;
  const lines = summaryMd
    .split(/\r?\n/)
    .map((line) => line.trim())
    .filter(Boolean);
  if (lines.length === 0) return null;
  return lines.slice(0, 4).join("\n").slice(0, 800);
}

/**
 * 状態カード用のエスカレーション表示値。 session 行の escalation_mode を正、
 * 理由と開始時刻は開いている escalation_event から読む
 * (spec/feature/escalation-mode.md §1)。
 */
async function readEscalationStatus(
  deps: ChatReadModelDeps,
  session: { id: string; escalation_mode?: number },
): Promise<SessionStatusSnapshot["escalation"]> {
  if ((session.escalation_mode ?? 0) !== 1) return { active: false, reason: null, started_at: null };
  const open = await deps.escalationsRepo?.findOpen(session.id) ?? null;
  return { active: true, reason: open?.reason ?? null, started_at: open?.started_at ?? null };
}
