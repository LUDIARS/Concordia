import type { Awaitable } from "../shared/awaitable.js";
import type { ProjectSufficiency } from "../harness/data-sufficiency.js";
import type { WorkPhaseView } from "../work/session-work-phase.js";
import type { Requester } from "../control/requester.js";
import type { MonitorProgress } from "./monitor-progress.js";

export type ChatPlatformName = "discord" | "slack";

export interface ChatMessageMetadata {
  source?: string;
  discord_user_id?: string;
  discord_message_id?: string;
  discord_channel_id?: string;
  slack_user_id?: string;
  scope?: string;
  attachment_paths?: string[];
  webhook_username?: string;
  webhook_avatar_url?: string;
  /** 巡回チャットの個別チャンネル (子会社 guild 等) の発言。 本社の Discord / Slack へ転記しない。 */
  patrol_discord_channel_id?: string;
}

export interface ChatMessageRelay {
  id: number;
  channel: string;
  sessionId: string | null;
  authorLabel: string;
  text: string;
  metadata: ChatMessageMetadata;
}

export interface SessionRelayState {
  sessionId: string;
  provider: string;
  repoPath: string;
  activeRepos: string[];
  targetProject?: string | null;
  branch: string | null;
  status: string;
  currentTask: string | null;
  roleLabel: string | null;
  delegationEmoji: string | null;
  delegationRunId: string | null;
  delegationParentSessionId: string | null;
  model: string | null;
  effortLevel: string | null;
  fastMode: boolean | null;
  subsidiaryId: string | null;
  requesterDiscordUserId?: string | null;
  startupInjectText?: string | null;
  startupContextPosted?: boolean;
  /** spawn 時に渡したタスク本文。 タスク未指定の spawn は null。 */
  startupTaskText?: string | null;
  /** タスク本文 message を投稿済みか。 */
  taskPosted?: boolean;
  /** 最初のタスク本文 message を pin 済みか。 */
  taskPinned?: boolean;
  /** この run が段階注入か (第 1 段階は調査ブリーフでタスク本文ではない)。 */
  stagedInjection?: boolean;
  /** 段階注入の第 2 段階 (実装タスク) が配信済みか。 */
  stagedFollowupDelivered?: boolean;
  sourceDiscordGuildId?: string | null;
  sourceDiscordChannelId?: string | null;
  /** ended_at (epoch sec)。 teardown 猶予窓 (egress の relay 判定) に使う。 */
  endedAt: number | null;
  webhookName?: string | null;
  webhookAvatarUrl?: string | null;
}

export interface SlackSessionIndexEntry {
  sessionId: string;
  provider: string;
  status: string;
  currentTask: string | null;
  roleLabel: string | null;
  updatedAt: number;
  waiting: boolean;
}

export interface SessionCardState {
  who: string;
  emoji: string | null;
  provider: string | null;
  model: string | null;
  effortLevel: string | null;
  currentTask: string | null;
  shortId: string;
  status: "active" | "ended";
  poem: string | null;
}

export interface SessionPromptRelayEvent {
  sessionId: string;
  provider: string;
  status: string;
  text: string;
  source: string;
}

export interface SessionTitleRelayEvent {
  sessionId: string;
  provider: string;
  status: string;
  title: string;
  source: string | null;
}

export interface SessionStatusTask {
  active_form: string | null;
  task_text: string;
}

export interface DelegatedChildStatus {
  runId: string;
  callName: string;
  taskLabel: string;
  childSessionId: string | null;
  status: string;
}

export interface SessionCacheSnapshot {
  gets: number;
  hits: number;
  hitRate: number;
  basis: "observed" | "measured" | "assumed";
  /** 費用 (USD) は Discord/Slack に出さないので、 チャット向けの snapshot には持たない (neco 決定 2026-12-06)。 */
}

export interface SessionStatusSnapshot {
  workPhase?: WorkPhaseView;
  sessionId: string;
  provider: string;
  model: string | null;
  effortLevel: string | null;
  fastMode: boolean | null;
  branch: string | null;
  repoPath: string;
  targetProject: string | null;
  currentTask: string | null;
  status: string;
  ageSec: number | null;
  roleLabel: string | null;
  sessionChannelId: string;
  inProgress: SessionStatusTask[];
  pending: Array<{ task_text: string }>;
  doneCount: number;
  concordiaPending: number;
  delegatedChildren: DelegatedChildStatus[];
  cache: SessionCacheSnapshot | null;
  sufficiency: ProjectSufficiency | null;
  contextBadge: string;
  contextPct: number | null;
  goalBadge: string;
  contextWarningRequesterUserId: string | null;
  /** エスカレーション中かどうか (spec/feature/escalation-mode.md §1)。 */
  escalation: { active: boolean; reason: string | null; started_at: number | null } | null;
}

export interface MonitorSnapshot {
  sessions?: Array<{ channelId: string; task: string | null; progress: MonitorProgress | null; goalAndGo: string }>;
  generatedAt: number;
  activeCount: number;
}

export interface PrQueueSnapshot {
  content: string;
}

export interface WorkflowTargetSnapshot {
  id: number;
  text: string;
  authorLabel: string;
  sessionId: string | null;
  repoPath: string | null;
  sessionActive: boolean;
}

export interface MonitorSnapshotOptions {
  canShowSession?: (sessionId: string) => Awaitable<boolean>;
  subsidiaryId?: string | null;
  channelForSession(sessionId: string): Awaitable<string | null>;
}

export interface PrQueueSnapshotOptions {
  channelForSession(sessionId: string): Awaitable<string | null>;
}

export interface ChatReadModel {
  getChatMessage(messageId: number): Awaitable<ChatMessageRelay | null>;
  getWorkflowTarget(chatId: number): Awaitable<WorkflowTargetSnapshot | null>;
  getLatestWorkflowTargetForSession(sessionId: string): Awaitable<WorkflowTargetSnapshot | null>;
  getLatestWorkflowTargetForChannel(channel: string): Awaitable<WorkflowTargetSnapshot | null>;
  getSessionRelayState(sessionId: string): Awaitable<SessionRelayState | null>;
  getSessionCardState(sessionId: string, status: "active" | "ended", poem?: string | null): Awaitable<SessionCardState | null>;
  getEndedSessionPoem(sessionId: string): Awaitable<string | null>;
  /** Slack Sessions Canvas 用の権威 DB snapshot。古い test adapter は未実装でもよい。 */
  listSlackSessionIndex?(): Awaitable<SlackSessionIndexEntry[]>;
  getSessionStatusSnapshot(sessionId: string, sessionChannelId: string): Promise<SessionStatusSnapshot | null>;
  getSessionPromptEvent(sessionId: string): Awaitable<SessionPromptRelayEvent | null>;
  getSessionTitleEvent(sessionId: string): Awaitable<SessionTitleRelayEvent | null>;
  getMonitorSnapshot(options: MonitorSnapshotOptions): Promise<MonitorSnapshot>;
  getPrQueueSnapshot(options: PrQueueSnapshotOptions): Promise<PrQueueSnapshot>;
  isSessionActive(sessionId: string): Awaitable<boolean>;
  isCodexSession(sessionId: string): Awaitable<boolean>;
  /** session を起動した人間 (最も古い人間 inject の入力者)。 古い test adapter は未実装でもよい。 */
  getSessionStarter?(sessionId: string): Awaitable<Requester | null>;
  getConfluxSlackChannel?(sessionId: string): Awaitable<string | null>;
}
