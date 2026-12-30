import { ChannelType, Events, type Client, type ClientEvents, type Guild, type TextChannel, type WebhookMessageCreateOptions,
  type MessageReaction, type PartialMessageReaction, type PartialUser, type User } from "discord.js";
import { kvConfigTransaction } from "../db/kv-config-table.js";
import { consultIntakeVoucherIssuer } from "./consult-intake-voucher.js";
import { tmpdir } from "node:os";
import { createDiscordPushWarning } from "./push-warning.js";
import { consultAttachmentDir, requesterFromSessionMetadata } from "../consultation/consult-attachments.js";
import { MeetingLinkStore } from "../meeting-links/store.js";
import { handleMeetingLinkInteraction, isMeetingLinkInteraction } from "../meeting-links/discord.js";
import { startChoresDiscord, type ChoresDiscord } from "./chores.js";
import { startDeskDiscord, type DeskDiscord, type DeskDiscordPort } from "./desk.js";
import { createChatRelaySurface } from "./chat-relay-surface.js";
import { createSessionChannelIdSnapshot } from "./session-channel-ids.js";
import type { DiscordChatRelayService } from "../discord-chat-relay/relay-service.js";
import { startHumanRequestDiscord, type HumanRequestDiscord } from "./human-request.js";
import { startManagementDiscord, type ManagementDiscord } from "./management.js";
import { ensureBountyReportChannel } from "./bounty-report-channel.js";
import { createMuseInstructionsPoster, ensureMuseInstructionsChannel } from "./muse-instructions-channel.js";
import type { InstructionEventListener } from "../agent-instructions/instruction-events.js";
import { startSprintDialogues, type SprintDialoguesDiscord } from "./sprint-dialogues.js";
import { startDailyGoalDiscord, type DailyGoalDiscord } from "./daily-goal-discord.js";
import type { DailyGoalSurfacePort } from "../daily-goal-run/surface-port.js";
import { createControlChannelDiscord, type ControlChannelDiscord, type ControlChannelPort } from "./control-channel.js";
import type { ControlChannelSurface } from "../control-session/channel-surface.js";
import type { ChatRepo } from "../db/chat-repo.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DelegationRepo } from "../db/delegation-repo.js";
import { HarnessAuditRepo } from "../db/harness-audit-repo.js";
import { filterByProjectScope } from "../subsidiary/project-scope.js";
import type { ConcordiaEvent } from "../events.js";
import { eventBus } from "../events.js";
import {
  makeChatMessageReactionsRepo,
  makeDiscordConfigRepo,
  makeDiscordMessageMapRepo,
  makeDiscordPendingQuestionsRepo,
  makeDiscordSessionChannelsRepo,
} from "../db/discord-repo.js";
import { makeDiscordTestSurfacesRepo } from "../db/discord-test-surfaces-repo.js";
import { makeDiscordReviewReportReceiptsRepo } from "../db/discord-review-report-receipts-repo.js";
import { makeSessionMessageDeliveryRepo } from "../db/session-message-delivery-repo.js";
import type { RevisorTestWorkflowSource } from "../pr/revisor-test-workflow-client.js";
import { detachFromCategory, ensureDeskChannel, ensureDiscordLayout, ensureIntakeChannel, type DiscordConfigSnapshot, type EnsureLayoutOptions } from "./config.js";
import { getEgressDedupStats, handleEvent as handleEgressEvent, isActiveRelayTarget } from "./egress.js";
import { relayDropRecorder, reportRelayDrop } from "./relay-health/drop-recorder.js";
import { createRelayStallMonitor, RELAY_STALL_TICK_MS } from "./relay-health/stall-monitor.js";
import { makeRelayStallRepo } from "./relay-health/stall-repo.js";
import { buildRelayHealthSnapshot } from "./relay-health/stall-snapshot.js";
import { handleMessage as handleIngressMessage } from "./ingress.js";
import { createHeldInputStore, HELD_INPUT_SWEEP_INTERVAL_MS } from "../conversation-hold/held-input-store.js";
import { discordArticleFlow } from "./knowledge-flow.js";
import { DirectorRepo } from "../director/repo.js";
import { renderCaseStatusCard } from "../director/step-card.js";
import { handleReactionAdd, handleReactionRemove } from "./reactions.js";
import { CompanyPinSharing } from "./company-pin-sharing.js";
import { shouldRestartDiscordBot } from "./gateway-policy.js";
import { type RwfRunOptions, type RwfRunResult, type WorkflowAction } from "../platform/reaction-workflow.js";
import { suspendedReactionHeadless } from "../platform/reaction-workflow-headless-gate.js";
import { getRwf } from "../platform/reaction-workflow-loader.js";
import {
  onSessionRegistered,
  onSessionStatusChanged,
  onSessionTitleChanged,
  onSessionWorkState,
  updateSessionSurfaceMetadata,
  pruneStatusCategoryChannels,
  reconcileEndedSessionChannels,
  reconcileOrphanedSessionChannels,
  reconcileLostSessionChannels,
  reconcileActiveSessionForumThreads,
  archiveStaleChannels,
} from "./session-channel.js";
import { createTaskWorkflowOrphanReconciler } from "./taskworkflow-orphan-reconcile.js";
import { ChannelWorkState, classifySessionMessageWorkSignal } from "./channel-work-state.js";
import { WORKING_POST_TEXT, WorkingPost } from "./working-post.js";
import type { SessionRelayState } from "../platform/chat-read-model.js";
import { replayPersistedTranscript, type TranscriptReplaySource } from "./transcript-replay.js";
import { deliverProgressStatusToDiscord, monitorRefreshMinutes, PROGRESS_STATUS_DROP_REASON } from "../session-plan/progress-status-policy.js";
import { upsertSessionStatusCard, deleteSessionStatusCard, reconcileLostStatusCards, getStatusChannelId } from "./session-status-card.js";
import { postDelegationThreadLink } from "./delegation-thread-link.js";
import { takeInjectAck } from "./inject-ack.js";
import { ccInjectMirrorPost } from "./cc-inject-mirror.js";
import { upsertMonitorChannelMessage } from "./monitor-channel.js";
import { canShareMonitorSource } from "./monitor-visibility.js";
import { isDiscordSilentEvent } from "./session-event-discord-policy.js";
import { startServiceStatusDiscord } from "./service-status.js";
import { upsertPrQueueChannelMessage } from "./pr-queue-channel.js";
import { buildTeamAdminPanel, upsertTeamAdminPanelMessage } from "./team-admin-panel.js";
import { startVestigiumErrorWatch, type ErrorMonitorHandle } from "./error-monitor.js";
import { reportError, looksLikeFailure } from "../errors.js";
import { WebhookPool } from "./webhook-pool.js";
import { readDiscordEnv, type DiscordEnv } from "./types.js";
import { dispatchInteraction, registerGuildCommands, type DiscordCommandDeps } from "./commands.js";
import {
  COMMAND_REGISTRATION_CHECK_MS,
  startCommandRegistrationWatch,
  workflowCommandSignature,
  type CommandRegistrationWatchHandle,
} from "./command-workflow.js";
import { toPermissionRequestsResolver } from "./permission-request-flag.js";
import type { WorkflowKey } from "../workflow/keys.js";
import { describeInteractionForLog, interactionAgeMs } from "./interaction-diagnostics.js";
import {
  delegationTemplateCache,
  invalidateAndRefreshDelegationTemplateCache,
  prewarmDelegationTemplateCache,
} from "./delegation-template-cache.js";
import { markQuestionMessageAnswered, postQuestion, resolveQuestionMessage } from "./question.js";
import { postPermissionRequest, type PermissionActionStore } from "./permission.js";
import { createChildLogger } from "../shared/logger.js";
import { isWorkPostChannel } from "../taskflow/project-work-actions.js";
import { receiveProjectWorkPost } from "./project-work-intake.js";
import { collectTeamMessage, discussionOwner } from "./team-discussion.js";
import { readTeamDiscussionHistory } from "./team-discussion-history.js";
import { startTeamDiscussionFacilitation } from "./team-discussion-conversation.js";
import { discordDiscussionAnswers } from "./team-discussion-answer.js";
import { parseInjectSource } from "../shared/inject-source.js";
import { eventSessionId } from "./projection.js";
import { resolveIntake } from "./intake-router.js";
import type { ChatPlatform } from "../platform/chat-platform.js";
import type { FederationEgressRequestFrame } from "../federation/protocol.js";
import { stopLifecycle } from "../platform/lifecycle.js";
import type { ChatReadModel } from "../platform/chat-read-model.js";
import { excubitorProjectCache } from "./excubitor-project-cache.js";
import { excubitorBaseUrl } from "../config/service-urls.js";
import { instrumentDiscord, recordDiscordInteractionAck } from "../instrumentation.js";
import { startInteractionAckProbe } from "./interaction-ack.js";
import { createForumProjectResolver } from "./forum-project-code.js";
import {
  createGuardAdvisoryPostClaims,
  executeForumSpawn,
  handleForumSpawnThread,
  forumModelChoices,
  parseForumSpawnTrigger,
  type ForumSpawnDeps,
  type ForumSpawnDepartment,
  type ForumSpawnThread,
} from "./forum-spawn.js";
import { suggestForumModelFromUsage } from "./forum-model-suggest-usage.js";
import { shouldResumeForumSpawn } from "./forum-discussion-policy.js";
import {
  handleForumSpawnIntakeReply,
  requestForumSpawnIntake,
  type ForumSpawnIntakeStore,
} from "./forum-spawn-intake.js";
import type { AnyThreadChannel, Message, PartialMessage } from "discord.js";
import { selectForumDelegationTemplate } from "./forum-delegation-selector.js";
import {
  resolveForumSessionSurface,
  fetchForumSessionThread,
  buildForumThreadTitle,
} from "./forum-session.js";
import { publicConsultationTitleEligible } from "../consultation/title-summary.js";
import { planStartupPosts, postSessionStartupContext } from "./session-startup-context.js";
import {
  postSessionTaskBody,
  stripDelegationInjectHeader,
  taskKindForInjectSource,
} from "./session-task-post.js";
import { postHumanTodoChange } from "./human-todo-post.js";
import { bindForumSpawnSession, resolveForumSpawnSourceThread } from "./forum-spawn-session.js";
import { createFederationEgressExecutor } from "./federation-egress.js";
import { handleFederationQuestionInteraction, isFederationQuestionInteraction } from "./federation-question-interaction.js";
import { withoutRequesterMention } from "./federation-question.js";
import {
  buildDomainReviewNoteComponents,
  domainReviewNoteReplyText,
  type NoteDeliveryView,
} from "./domain-review-note-choice.js";
import { handleDomainReviewNoteInteraction, isDomainReviewNoteInteraction } from "./domain-review-note-interaction.js";
import { buildTaskflowDecisionMessage } from "./taskflow-decision-message.js";
import { scheduleBootForumReconciliations } from "./boot-forum-reconcile.js";
import { buildTestForumCandidates, reconcileTestForum } from "./test-forum-reconcile.js";
import { createTestForumDiscordAdapter, refreshTestForumControls } from "./test-forum-discord.js";
import { createTestForumQaHooks } from "./test-forum-qa.js";
import { resolveSessionMentions } from "./test-forum-mentions.js";
import { handleTestForumMessage } from "./test-forum-message.js";
import { startCloudForum, tryStartCloudForum } from "./cloud-forum-runtime.js";
import { callConcordia } from "./commands/_util.js";
import { createConversationIngressPort } from "./conversation-ingress.js";
import { createTestForumRefreshTrigger } from "./test-forum-trigger.js";
import type { RevisorLocalPrMerger, RevisorLocalPrReader } from "../pr/revisor-client.js";
import { readTestSurfaceId } from "./test-forum-session.js";
import { readSessionWorkPhase } from "../work/session-work-phase.js";
import { startForumPhaseTitleSync } from "./forum-phase-sync.js";
import { buildContextReport } from "./context-report.js";
import { formatContextUsageLine, readContextUsage } from "../cost/context-usage.js";
import { renderPlanCard } from "./plan-card.js";
import { recordPlanCardMessageId, recordQuestionCardMessageId } from "./phase-index.js";
import { ensureTeamDiscordLayout } from "./team-provision.js";
import type { TeamRoleGuildDirectory } from "./team-role-assignment-guild.js";
import type { AssignTeamRole } from "../team-role-assignments/assign.js";
import { createGoalDeliveryStore } from "../db/team-goal-announcement-repo.js";
import { postTeamAuditCard } from "./team-audit-card.js";
import { postTeamCard } from "./team-post-card.js";
import { resolveTeamCardChannel, type TeamCardKind } from "../shared/team-card-routing.js";
import { resolveTeamSessionForumId } from "./team-session-surface.js";
import { TeamsRepo } from "../db/teams-repo.js";
import { createTeamOwnershipSnapshot } from "./team-ownership-snapshot.js";
import { DepartmentsRepo, type DepartmentRow } from "../db/departments-repo.js";
import { RequesterProfilesRepo } from "../db/requester-profiles-repo.js";
import { PersonalDataRepo } from "../db/personal-data-repo.js";
import { attachMessageDeleteFollow } from "./message-delete-follow.js";
import { UseCasesRepo } from "../db/use-cases-repo.js";
import { parseDepartmentSettings } from "../departments/settings.js";
import { PrivateConsultationsRepo } from "../db/private-consultations-repo.js";
import { StaffRepo } from "../db/staff-repo.js";
import { roleAtLeast } from "../staff/roles.js";
import { PrivateConsultationService } from "../consultation/private-consultation-service.js";
import { isProjectlessConsultDepartment } from "../consultation/projectless-consult.js";
import { guildMemberIds } from "./guild-member-ids.js";
import { createConsultationClosure } from "./consult-closure-wiring.js";
import { restoreConsultChannel } from "./consult-channel-restore.js";
import { consultRoleTitleOfMember, departmentConsultRoles } from "./consult-discord-role.js";
import { purgeClosedTestThreads } from "./test-forum-purge.js";
import { dailySweepDay } from "../consultation/closure-policy.js";
import { join } from "node:path";
import { SessionMessagesRepo } from "../db/session-messages-repo.js";
import type { ConsultCommandDeps } from "./commands/consult.js";
import { HideoutRepo } from "../db/hideout-repo.js";
import { HideoutService } from "../consultation/hideout/service.js";
import { hideoutApproverRole } from "../consultation/hideout/approver-role.js";
import { HIDEOUT_CATEGORY_KEY } from "./hideout-channel.js";
import { hideoutDiscord } from "./hideout-discord.js";
import { isHideoutChannel } from "./hideout-ingress.js";
import { createBountyFlowDeps } from "./bounty-wiring.js";
import { readBountyOperatorToken } from "../bounty/operator-credentials.js";
import { BountyReportersRepo } from "../db/bounty-reporters-repo.js";
import { LEGACY_PRIVATE_CATEGORY_KEY, PRIVATE_CATEGORY_KEY } from "./private-channel-discord.js";
import { PrivateChannelsRepo } from "../db/private-channels-repo.js";
import { createPrivateChannelProvisioner, type PrivateChannelProvisioner } from "./private-channel-provisioner.js";
import { bindPrivateConsultSession, privateConsultPrompt } from "./consult-session.js";
import { ConsultationPublicationsRepo, type ConsultationPublicationRow } from "../db/consultation-publications-repo.js";
import type { DriveSyncResult } from "../consultation/drive-transfer-service.js";
import { buildProposalRequest } from "../consultation/proposal-request.js";
import { buildPublicationCard } from "./consult-publication.js";
import { isOutputEnabled, resolveSessionOutputMode } from "../departments/output-policy.js";
import type { DepartmentOutputItem } from "../departments/settings.js";
import { departmentSessionForumId, ensureDepartmentForum, needsDepartmentForum, sessionForumNameFor } from "./department-forum.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { answerAutoLoopQuestion, startAutoLoopDiscord } from "./auto-loop.js";
import { answerTriageQuestion, startTriageDiscord, type TriageDiscordControls } from "./actio-triage.js";
import type { DomainReviewPostPort } from "../domain-review/service.js";
import { createDiscordDomainReviewPoster } from "./domain-review-post.js";
import { MemoriaClient } from "../memoria/client.js";
import { DiscordGatewayPool } from "./gateway-pool.js";
import type { SessionInjectEmitter } from "../shared/injection-provenance.js";
import { OWNER_ONLY_REPLY, deliverOwnerRequestNotice, type OwnerRequestNotice } from "../staff/owner-request-notice.js";
import { mayAnswerQuestion } from "./question-authorization.js";
import type { Awaitable } from "../shared/awaitable.js";
import type { DbPort } from "../db/port/types.js";

/**
 * スレッドタイトルに載せる作業リポ群。 Lictor が active repo を 1 本も報告して
 * いない間は repo_path (登録時の cwd) にフォールバックする。
 */
function readActiveRepos(state: SessionRelayState | null | undefined): string[] {
  if (!state) return [];
  return [...new Set([
    ...(state.targetProject ? [state.targetProject] : []),
    ...(state.activeRepos.length > 0 ? state.activeRepos : [state.repoPath]),
  ])];
}

const discordLog = createChildLogger("discord");
// Discord autocomplete must acknowledge within three seconds. Leave time for
// formatting and the gateway response even when the local Memoria service stalls.
const AUTOCOMPLETE_MEMORIA_TIMEOUT_MS = 2_000;
// warn/error のうち「失敗」を表すものは reportError 経由で error.reported に集約する。
// (cost channel unavailable 等の非失敗 warn はノイズになるので looksLikeFailure で除外)
const log = {
  info: (m: string) => discordLog.info(m),
  warn: (m: string) => {
    discordLog.warn(m);
    if (looksLikeFailure(m)) reportError("discord", m);
  },
  error: (m: string) => {
    discordLog.error(m);
    reportError("discord", m);
  },
};

/**
 * 作業状態をセッションチャンネルへ反映する。
 *
 * Anatomia の state-machine 規約 (preset stateAccessPath) は「名前が `State` で終わる
 * 関数は `Transition` / `Apply` / `Reduce` からのみ呼べる」と定めている。
 * `onSessionWorkState` はその状態ノード側で、 起動関数 (`startDiscordBot`) から直に
 * 呼ぶと severity=error の違反になり、 **その関数を触る PR がすべてブロックされる**。
 *
 * 反映処理をこの入口に閉じ込めることで、 規約が意図するとおり「状態への出入りは
 * Apply を通す」形になる。 挙動は変えていない。
 *
 * 名前が `sessionWorkStateApply` なのは規約の照合が **大文字小文字を区別する**ため
 * (`new RegExp("Transition|Apply|Reduce")`)。 `applySessionWorkState` のように小文字で
 * 始めると許可パターンに合致せず、 ラッパを挟んでも違反のままになる。 併せて末尾が
 * `Apply` なので `State$` にも当たらず、 この入口自体が状態ノード扱いされることもない。
 */
async function sessionWorkStateApply(
  deps: Parameters<typeof onSessionWorkState>[0],
  input: Parameters<typeof onSessionWorkState>[1],
): Promise<void> {
  await onSessionWorkState(deps, input);
}

// 許可要求の投稿可否は「都度解決」 の形で持つ (W6)。 判定本体と resolver は
// permission-request-flag.ts に置き、 ここは既存の import 経路を保つ再輸出。
export { shouldPostPermissionRequestToDiscord } from "./permission-request-flag.js";

export type DiscordHeadlessRunner = (
  prompt: string,
  opts?: RwfRunOptions & { timeoutMs?: number; conversationOnly?: boolean; signal?: AbortSignal; recordPrompt?: boolean; allowedTools?: readonly string[] },
) => Promise<RwfRunResult>;
export type DiscordRepinSession = (sessionId: string) => Promise<{ ok: boolean; path?: string | null; error?: string }>;

export interface DiscordBotDeps {
  actioTriage?: TriageDiscordControls;
  listAutoLoopCategories?(): Promise<string[]>;
  teamRoleAssignments?: { assign: AssignTeamRole; guilds: TeamRoleGuildDirectory };
  backlogAdmission?: (guildId: string, channelId: string) => Promise<boolean>;
  /** 委託の repo (口へ移った非同期の版)。 */
  delegation: DelegationRepo;
  /** セッション系の表 (sessions・発言・既読・配送) を読み書きする口。 */
  dbPort: DbPort;
  /** project code の登録 (読み取りは写しから同期で返す。起動の流れで `ready` を待ってから渡す)。 */
  projectCodes: ProjectCodesRepo;
  /**
   * 人間がセッションのチャンネルへ投稿し inject が通った直後に呼ばれる。
   * 未回答質問の通知 (spec/feature/approval-inbox.md §3.2) の起点。未注入なら通知しない。
   */
  onHumanReturn?: (sessionId: string, channelId: string, userId: string) => void | Promise<void>;
  readModel: ChatReadModel;
  chatRepo: ChatRepo;
  /**
   * 巡回の投稿先 (個別チャンネル) なら、 その会話を記録する chat channel。 違えば null。
   * 返信でない会話も取り込む (即応はしない。 追投稿の観測と学習に使う)。
   */
  patrolChannelFor?: (discordChannelId: string) => Promise<string | null>;
  /**
   * 指定チャンネルの発言をサービスへ中継し、 返事を投稿する (spec/feature/discord-chat-relay.md)。
   * 未配線なら中継しない。 本社/子会社の runtime で同じものを共有する (messageId の重複転送を防ぐ)。
   */
  discordChatRelay?: DiscordChatRelayService | null;
  sessionsRepo: SessionsRepo;
  /** 本社/子会社で token 単位の物理 Discord Client を共有する。未指定は private pool。 */
  gatewayPool?: DiscordGatewayPool;
  /** Revisor の Open / Test OK 一覧。Test Forum の候補正本として使う。 */
  revisorTestWorkflow?: RevisorTestWorkflowSource;
  revisor?: RevisorLocalPrReader & RevisorLocalPrMerger;
  /**
   * channel 作成前に届いた transcript frame の埋め戻し (transcript-replay) に使う。
   * 省略時は replay をスキップ (standalone worker 等、 repo を持たない構成)。
   */
  transcriptLogs?: TranscriptReplaySource & { maxId(sessionId: string): Awaitable<number> };
  /** Concordia の依頼 (chat-reply / title-suggest 等の pending tasks) の集計に使う. */
  /** PR キューの自動更新メッセージ / pr.changed 再描画に使う. */
  /**
   * 子会社一覧を live 解決する (本社モニターの「本社/子会社別コスト」用)。 本社 Bot のみ
   * 渡され、 子会社 Bot には渡さない (subsidiary モードでは無視 = 他子会社の漏洩防止)。
   */
  listSubsidiaries?: () => Promise<Array<{ id: string; name: string }>>;
  concordiaUrl: string;
  /**
   * 拠点: 本社から起動したセッションの質問カードでは依頼者をメンションしない (SPEC-FED-SITE-FORUM-PARITY)。
   * メンションは起動した側 (本社の投稿) にだけ付ける。
   */
  suppressQuestionMention?: (sessionId: string) => Awaitable<boolean>;
  /**
   * 拠点の扱いの発言・回答を連合へ渡す。 拠点の持ち主でない人の操作は渡さず `denied` を返す
   * (本社の会話にもしない。 SPEC-FED-OWNER-CHECK)。
   */
  routeFederationIngress?: (input: { guildId: string; channelId: string; messageId: string; authorId: string; authorLabel: string; text: string; ts: number; appliedTagNames?: readonly string[]; answer?: { question_id: number; option_indexes: number[] } }) => import("../federation/site-actor.js").FederationIngressRouteResult;
  /** その発言が拠点へ転送される場所か (送らずに確かめる)。 持ち主でない人の発言を保留する判定に使う。 */
  federationRoutesIngress?: (input: { guildId: string; channelId: string; appliedTagNames?: readonly string[] }) => boolean;
  /** 拠点へ配送したスレッドで、 その人が配送先の拠点の持ち主か (SPEC-FED-OWNER-CHECK 案 A)。 */
  isFederationSiteOwner?: (input: { channelId: string; userId: string }) => boolean;
  /**
   * 発言者が持ち主から見て誰か (owner / trusted / other。 owner-principal.ts)。 セッションへの発言を
   * 渡すか保留するかに使う。 未注入なら全員 other (fail-closed)。 spec/feature/conversation-hold.md。
   */
  inputAuthority?: import("../staff/owner-principal.js").InputAuthorityResolver;
  /** 保留中の入力の保存期間 (ミリ秒)。 未指定は 24 時間。 */
  heldInputTtlMs?: number;
  /** Session forum の拠点タグ付き投稿を拠点での起動へ渡す (federation-link.md §本社からのセッション起動)。 */
  routeRemoteSpawn?: import("./forum-spawn.js").ForumSpawnDeps["routeRemoteSpawn"];
  /** `/spawn site:` の拠点候補と起動の受け渡し (本社 runtime だけが渡す)。 */
  spawnSites?: import("./command-port.js").SpawnSitePort;
  resolveForumSiteTags?: () => Promise<readonly string[]>;
  setFederationEgressExecutor?: (executor: ((request: FederationEgressRequestFrame) => Promise<{ ok: boolean; error?: string }>) | null) => void;
  /** 拠点のセッションを映す Session フォーラム投稿の口 (SPEC-FED-SITE-SESSION-MIRROR)。 */
  setFederationMirrorPostOpener?: (opener: ((input: { title: string; text: string }) => Promise<{ guildId: string; channelId: string }>) | null) => void;
  /**
   * ドメインレビュー投稿口を Cc core へ渡す (federation egress と同型の遅延束縛)。
   * 投稿には guild ハンドルが要るので、 ready 後に Bot 側から登録する。
   * chat を worker で動かす構成では backend 側の参照は null のままで、
   * ドメインレビューは理由付きで見送られる。
   */
  setDomainReviewPoster?: (poster: DomainReviewPostPort | null) => void;
  /** ローカルクローン親 (Memoria 解決用)。 リアクションワークフローの headless cwd に使う。 */
  workspaceRoot?: string;
  /** 設定 GUI (AdminState) で上書き可能な workspaceRoot を bot start 時に live 解決する。 */
  resolveWorkspaceRoot?: () => string;
  /** 複数ワークスペースルートを bot start 時に live 解決する (Memoria は実在ルートを採用)。 */
  resolveWorkspaceRoots?: () => string[];
  /** 自動巡回通知でメンションする Discord user ID。通知時に live 解決する。 */
  resolveMentionUserId?: () => string | null;
  /** リアクションワークフローの安全弁の既定値 (env 由来)。 resolve 未指定時のフォールバック。 */
  reactionWorkflowEnabled?: boolean;
  /** 安全弁を bot 稼働中に live 評価する (設定 GUI トグルを再起動なしで反映)。 */
  resolveReactionWorkflowEnabled?: () => boolean;
  /** ユーザ設定の 絵文字→アクション 上書き写像を live 解決する。 */
  resolveReactionMappings?: () => Record<string, WorkflowAction>;
  /** アクション別ポリシー (子会社可否/要求権限) を live 解決する。 */
  resolveReactionActionPolicies?: () => import("../platform/reaction-workflow-capability.js").WorkflowActionPolicies;
  /**
   * スキルカタログ (`.claude/skills` / `.claude/commands`) の参照口。 RWF の
   * 「絵文字 → スキル」エントリが headless 実行で SKILL.md 本文を渡すのに使う。
   */
  skillCatalog?: import("../platform/reaction-workflow.js").RwfSkillCatalogPort;
  /**
   * `project_codes.domain_review` の解決 (🪬 の OFF 判定)。 "unknown" は判定不能。
   */
  resolveDomainReviewEnabled?: (repoPath: string | null) => boolean | "unknown";
  /**
   * 社員名簿 (staff_members) の役職に基づく権限判定。 未注入は deny 側 (fail-closed)。
   * spec/feature/staff-roster.md §3 (capability → 最低役職 / ゲート位置)。
   */
  /**
   * リアクションワークフローの発火可否。 発火自体は誰でも可 (`reaction_workflow` =
   * ヒラ社員) なので実質は素通しゲート。 実行可否は下の `hasStaffCapability` が決める。
   */
  isReactionWorkflowUserAllowed?: (userId: string) => boolean;
  /** 📚 で記事を取り込めるか (knowledge_intake)。 未注入は deny。 */
  isKnowledgeIntakeUserAllowed?: (userId: string) => boolean;
  /**
   * リアクションワークフローの各アクションが要求する権限の判定。 リアクション自体は
   * 誰でも押せるので、 発火可否ではなく「指示の内容が実行できるか」を見る。
   */
  hasStaffCapability?: (userId: string, capability: import("../staff/roles.js").StaffCapability) => boolean;
  /** セッションの spawn / delegation 起動 (Cc の持ち主だけ)。 */
  isLaunchUserAllowed?: (userId: string) => boolean;
  /**
   * Discord ユーザーが Cc の持ち主か (env だけで決まる。 owner-principal.ts)。 ツールの許可・
   * AI の質問への回答に使う。 未注入なら誰も持ち主でない (fail-closed)。
   */
  isOwnerUser?: (userId: string) => boolean;
  /** 持ち主の Discord ユーザー ID。 持ち主でない人の依頼を DM で伝える宛先。 */
  ownerUserIds?: () => readonly string[];
  /** セッションの end-session (管理職以上)。 */
  isSessionEndUserAllowed?: (userId: string) => boolean;
  /** キルスイッチ = Excubitor 経由のサービス起動 / 再起動 (Cc の持ち主だけ)。 */
  isKillSwitchUserAllowed?: (userId: string) => boolean;
  /** 兄弟サービスの設定・接続診断。 */
  checkDependencies?: DiscordCommandDeps["checkDependencies"];
  /**
   * PR 一覧 / 提出 / マージ (📋 / 📮 / 🔀 と操作パネル) の実体。 Revisor local PR の提出は
   * `POST /v1/prs/local` と同じ関数、 マージは指示者ベースの認可を通す。
   * 未注入なら PR 操作は実行せず、 その理由を返す (無言スキップにしない)。
   */
  prOperations?: DiscordCommandDeps["prOperations"];
  /**
   * `/powershell` と 👈 🙏 の実行口 (本社 Bot だけに配線する)。 子会社 runtime には渡さない。
   */
  powerShell?: DiscordCommandDeps["powerShell"];
  /** デイリーゴール自走の確定・停止・カード配達の口 (本社 Bot だけ)。 */
  dailyGoals?: DailyGoalSurfacePort;
  /** 管制チャンネルの受付と、管制の巡回へ Discord 面を差し込む口 (本社 Bot だけ。spec/feature/control-session.md)。 */
  controlSession?: ControlChannelPort & { attachChannel(surface: ControlChannelSurface | null): void };
  /** 指令ブリッジの出来事を「muse-指令」チャンネルへ流す口 (本社 Bot だけ。spec/feature/agent-instructions-bridge.md CC-INST-INV-08)。 */
  agentInstructionEvents?: { attach(listener: InstructionEventListener | null): void };
  /** 依頼窓口 (Cc v5、本社 Bot だけ。spec/feature/request-desk.md)。無ければ窓口チャンネルを受け付けない。 */
  requestDesk?: DeskDiscordPort;
  /** 人間依頼の OK を管制カードへ伝える (Cc v5、spec/feature/control-cards.md)。 */
  humanRequestDone?: (input: { sessionMessageId: number; index: number; userId: string }) => void;
  runHeadless: DiscordHeadlessRunner;
  teamDiscussionImageInput?: boolean;
  repinSession: DiscordRepinSession;
  /**
   * Override for workflow-triggered session injects. In the embedded backend
   * this is the in-process event bus. In the standalone Discord worker it
   * posts to the backend API so the session WS receives the inject.
   */
  emitSessionInject?: SessionInjectEmitter;
  /**
   * AskUserQuestion 回答の in-process 直呼び。embedded backend は
   * control/answer-question.ts を注入し、self-fetch (自プロセスへの HTTP) を回避する。
   * standalone chat-worker は未指定のまま → HTTP + リトライにフォールバック。
   */
  answerQuestion?: DiscordCommandDeps["answerQuestion"];
  pushWarningBridge?: import("../platform/push-warning.js").PushWarningBridge;
  /**
   * 実効接続設定を解決する関数 (DB+env)。 start のたびに呼ぶので、 設定変更後の
   * restart で即反映される。 省略時は env (CONCORDIA_DISCORD_*) のみ。
   */
  resolveConfig?: () => DiscordEnv;
  /**
   * ワークフロー有効化フラグを都度解決する。 無効なワークフローは slash command を
   * guild へ登録せず、 リアクション購読も張らない。 値の変化は稼働中に検知して
   * 登録側を張り替える。 未注入なら全て有効 (既存構成の挙動を変えない)。
   */
  resolveWorkflowEnabled?: (key: WorkflowKey) => boolean;
  onRuntimeState?: (state: { running: boolean; status: string; error?: string }) => void;
  /**
   * 子会社モード。 指定すると:
   *  - config / session-channels を `sub:<id>` scope で namespacing (本社と混ざらない)。
   *  - その子会社が起こしたセッションのみ 3 カテゴリに写す (subsidiary-only 可視)。
   *  - 出張先からの作業指示をガードゲートに通す (intake チャンネル → 専用 delegation)。
   *  - bot 自身のメンションを抑制 (高頻度カテゴリのデフォルト通知ミュート)。
   * spec/feature/subsidiary-delegation.md §3。
   */
  subsidiary?: {
    id: string;
    /** intake (受付) チャンネル id。 ここへの新規メッセージ = 修正依頼。 */
    intakeChannelId: string | null;
    /** 依頼 1 件をガード→記録→delegation まで処理し replyText を返す。 */
    process: (userId: string, userLabel: string, instruction: string) => Promise<{ replyText: string }>;
    /** 当該ユーザがロック済みか。 */
    isLocked: (userId: string) => boolean | Promise<boolean>;
    /** Forum spawn 前のガード (spawn せず評価 + 監査のみ)。 spec §3.1。 */
    guardInstruction?: (input: { userId: string; userLabel: string; instruction: string })
      => Promise<{ ok: boolean; replyText: string }>;
    /**
     * この子会社が関係する project 名を live 解決する。 Test forum に載せる Revisor
     * local PR と forum spawn はこの集合に属するものだけ。 空は「1 件も許可しない」。
     * 子会社モードでは fail-closed のため必須。 spec §3.4。
     */
    resolveProjects: () => readonly string[];
  };
  /**
   * 本社内の軽量窓口 (desk)。 子会社と違い **本社 Bot にそのまま相乗り**する:
   * scope / 可視範囲 / レイアウトは本社のままで、 「タスク依頼」チャンネルを 1 本作り、
   * そこへの投稿だけを子会社と同じガードゲートに通す。 Bot は新たに接続しない。
   * spec/feature/subsidiary-delegation.md §9。
   */
  desk?: {
    id: string;
    /** 依頼チャンネル名 (既定「タスク依頼」)。 */
    channelName: string;
    /** 手動指定の channel_id (あれば自動作成せずこれを使う)。 */
    channelId: string | null;
    process: (userId: string, userLabel: string, instruction: string) => Promise<{ replyText: string }>;
    isLocked: (userId: string) => boolean | Promise<boolean>;
    /** 自動作成で解決した channel id を永続化するための通知。 */
    onChannelResolved?: (channelId: string) => Promise<unknown>;
  };
}
export type DiscordBotHandle = ChatPlatform;

/** 自社のチームの写しを読み直す間隔。 */
const TEAM_OWNERSHIP_REFRESH_MS = 5_000;
/** セッション中継に割り当て済みのチャンネルの写しを読み直す間隔。 */
const SESSION_CHANNEL_IDS_REFRESH_MS = 5_000;

export async function startDiscordBot(deps: DiscordBotDeps): Promise<ChatPlatform | null> {
  const meetingLinks = new MeetingLinkStore(deps.dbPort);
  // 受付が確かめた依頼者を相談 API の起動へ渡す控え (Cc の DB の口に作る)。
  const consultIntakeVoucher = consultIntakeVoucherIssuer(deps.dbPort);
  const env = deps.resolveConfig ? deps.resolveConfig() : readDiscordEnv();
  // W6: 許可要求の投稿可否は起動時スナップショットではなく都度解決する。
  // (env を直接見ていた頃は Web UI で変えても再起動まで効かなかった)
  const resolvePermissionRequestsEnabled = toPermissionRequestsResolver(deps.resolveConfig ?? env);
  const isWorkflowEnabled: (key: WorkflowKey) => boolean =
    deps.resolveWorkflowEnabled ?? (() => true);
  if (!env.enabled) {
    log.info("discord disabled (enabled != 1); skip");
    return null;
  }
  if (!env.token || !env.guildId) {
    log.warn("discord token / guild_id missing (設定ページ or CONCORDIA_DISCORD_*); skip");
    return null;
  }

  // 子会社 scope: config / session-channels の namespacing と subsidiary-only 可視に使う。
  const scope = deps.subsidiary ? `sub:${deps.subsidiary.id}` : "";
  const subsidiaryId = deps.subsidiary?.id ?? null;
  // 起動以外のセッション運用操作 (session_control, 管理職以上)。 起動 (session_spawn) は
  // ヒラ社員に開いたので、 運用操作をそれに相乗りさせない。 未注入は deny (fail-closed)。
  const isSessionControlUserAllowed = deps.hasStaffCapability
    ? (userId: string) => deps.hasStaffCapability!(userId, "session_control")
    : undefined;
  // 本社/子会社の logical runtime は同一 token の物理 Client を共有し、 **全 guild** の
  // gateway イベントを受ける。 そのまま処理すると interaction の二重 ack
  // (Unknown interaction / already acknowledged) や、 子会社 guild の /spawn を本社
  // Client が拾って本社側にセッションを作る、 等が起きる。 自分の guild 以外のイベントは
  // 全ハンドラ入口で捨てる (guildId が無い DM 等も対象外)。
  const inScope = (guildId: string | null | undefined): boolean => guildId === env.guildId;
  // 子会社は本社のような雑談 (meta) / pr-queue / errors を持たない slim 構成 (ユーザ要望)。
  const layoutOpts: EnsureLayoutOptions = {
    ...(deps.subsidiary
      ? { includeMetaChannels: false, includePrQueue: false, includeErrors: false, includeTeamAdmin: false }
      : {}),
    forumMode: env.forumMode !== false,
  };
  const workspaceRoots = deps.resolveWorkspaceRoots?.()
    ?? [deps.resolveWorkspaceRoot?.() || deps.workspaceRoot || process.cwd()];
  const projectCodesRepo = deps.projectCodes;
  const projectResolver = createForumProjectResolver(() => projectCodesRepo.list());
  // 受付 (intake) チャンネル: 手動 channel_id があればそれを優先 (override)、 無ければ
  // ClientReady で自動作成して埋める。 ingress のゲートはこの値で受付チャンネルを判定する。
  let subsidiaryIntakeChannelId: string | null = deps.subsidiary?.intakeChannelId ?? null;
  // 本社内 desk の依頼チャンネル。 子会社の受付と同じく手動 id 優先 → 無ければ ClientReady で自動作成。
  let deskChannelId: string | null = deps.desk?.channelId ?? null;

  const gatewayLease = (deps.gatewayPool ?? new DiscordGatewayPool()).acquire(env.token);
  const client = gatewayLease.client;
  const isOwnerUser = (userId: string): boolean => deps.isOwnerUser?.(userId) === true;
  /** 持ち主でない人の起動などを、 持ち主への依頼として DM で伝える (届いたら true)。 */
  const notifyOwnerRequest = (notice: OwnerRequestNotice): Promise<boolean> => deliverOwnerRequestNotice({
    ownerIds: deps.ownerUserIds?.() ?? [],
    send: async (ownerId, text) => {
      const user = await client.users.fetch(ownerId);
      await user.send({ content: text.slice(0, 1900), allowedMentions: { parse: [] } });
    },
    log,
  }, notice);

  const configRepo = makeDiscordConfigRepo(deps.dbPort, scope);
  const sessionChannelsRepo = makeDiscordSessionChannelsRepo(deps.dbPort, scope);
  // 受信の振り分けは同期で決めるので、 割り当て済みのチャンネルは写しから答え、 中継の直前に DB で確かめ直す。
  const sessionChannelIds = createSessionChannelIdSnapshot(sessionChannelsRepo, log);
  const chatRelaySurface = deps.discordChatRelay
    ? createChatRelaySurface({
      service: deps.discordChatRelay,
      // セッション中継に割り当て済みのチャンネル・スレッドは中継しない (DCR-INV-02)。
      isSessionRelayChannel: (channelId) => sessionChannelIds.has(channelId),
      confirmSessionRelayChannel: async (channelId) => (await sessionChannelsRepo.findByChannelId(channelId)) !== null,
      botUserId: () => client.user?.id ?? null,
      log,
    })
    : null;
  const testSurfacesRepo = makeDiscordTestSurfacesRepo(deps.dbPort, scope);
  const reviewReportReceiptsRepo = makeDiscordReviewReportReceiptsRepo(deps.dbPort, scope);
  // reconcile close / スレッド投稿が共有するテスト・QA hooks。 close 時は旧経路の
  // delegation run (qa_run_id) に加え、 テスト開始で紐付いた session_id も畳む
  // (マージ等で投稿が閉じたら関連セッションも終わらせる)。
  const testForumQaBase = createTestForumQaHooks({
    concordiaUrl: deps.concordiaUrl,
    workspaceRoots,
    subsidiaryId,
    log,
  });
  const testForumQa = {
    ...testForumQaBase,
    end: async (surface: import("../db/discord-test-surfaces-repo.js").DiscordTestSurfaceRow) => {
      await testForumQaBase.end(surface);
      if (surface.session_id && (await deps.sessionsRepo.findSession(surface.session_id))?.status === "active") {
        const ended = await callConcordia<{ ok: boolean }>(
          deps.concordiaUrl,
          "DELETE",
          `/v1/sessions/${encodeURIComponent(surface.session_id)}`,
        );
        if ("error" in ended) {
          log.info(`test-forum session end skipped session=${surface.session_id}: ${ended.error}`);
        }
      }
    },
  };
  const delegationRepo = deps.delegation;
  const resolveLayoutOpts = async (): Promise<EnsureLayoutOptions> => ({
    ...layoutOpts,
    sessionForumTemplates: await delegationRepo.listTemplates(),
    sessionForumSiteTags: await deps.resolveForumSiteTags?.() ?? [],
    // 既定部署の名前に揃える (departments.md §9.2)。 無ければ「Session」。
    sessionForumName: sessionForumNameFor(await departmentsRepo.findDefault(subsidiaryId ?? null), subsidiaryId ?? null),
  });
  // このセッションがこの Bot の可視範囲 (subsidiary-only / 本社) に属するか。
  // 子会社 Bot は metadata.subsidiary_id 一致のみ、 本社 Bot は subsidiary_id 無しのみ写す。
  const ownsSession = async (sessionId: string): Promise<boolean> => {
    const sid = (await deps.readModel.getSessionRelayState(sessionId))?.subsidiaryId ?? null;
    return subsidiaryId ? sid === subsidiaryId : !sid;
  };
  const isActiveDiscordSession = async (sessionId: string): Promise<boolean> => {
    const session = await deps.readModel.getSessionRelayState(sessionId);
    const row = await sessionChannelsRepo.findBySessionId(sessionId);
    return isActiveRelayTarget(session?.status ?? null, row?.status ?? null);
  };
  const messageMap = makeDiscordMessageMapRepo(deps.dbPort);
  const sessionMessageDeliveryRepo = makeSessionMessageDeliveryRepo(deps.dbPort);
  const reactionsRepo = makeChatMessageReactionsRepo(deps.dbPort);
  const pendingQuestionsRepo = makeDiscordPendingQuestionsRepo(deps.dbPort);
  const permissionActions: PermissionActionStore = new Map();
  const pushWarning = deps.pushWarningBridge ? createDiscordPushWarning({ client, sessions: deps.sessionsRepo, channels: sessionChannelsRepo,
    bridge: deps.pushWarningBridge,
    owns: ownsSession, isAllowed: (userId) => deps.isKillSwitchUserAllowed?.(userId) === true,
    warn: (message) => log.warn(message) }) : null;
  // Session forum spawn の不足情報 (関係プロジェクト / タスク内容) の回答待ち。
  const forumSpawnIntakes: ForumSpawnIntakeStore = new Map();
  // spawn 再入 (質問回答) のたびに同じガード所見を繰り返さない。
  const guardAdvisoryPostClaims = createGuardAdvisoryPostClaims();

  const resolveReactionSafetyValve =
    deps.resolveReactionWorkflowEnabled ?? (() => deps.reactionWorkflowEnabled ?? false);
  const reactionWorkflowEnabled = (): boolean =>
    isWorkflowEnabled("reaction") && resolveReactionSafetyValve();
  const emitSessionInject: SessionInjectEmitter = deps.emitSessionInject ?? ((
    sessionId,
    text,
    source,
    provenance,
  ) =>
    eventBus.emit({
      type: "session.inject",
      target_session_id: sessionId,
      text,
      source,
      ...(provenance ? { provenance } : {}),
      ts: Math.floor(Date.now() / 1000),
    }));

  // Astra With Sidecar の論理会話の受付。 判断と保存は backend (worker 構成でも同じ経路)。
  const conversationIngress = createConversationIngressPort(deps.concordiaUrl);
  // 持ち主でない人の発言の保留 (メモリだけ。 期限で消す)。 spec/feature/conversation-hold.md。
  const heldInputs = createHeldInputStore({ ttlMs: deps.heldInputTtlMs });

  // リアクションワークフロー: runner は常に構築し、 安全弁は handle() 内で live 評価。
  // → 設定 GUI トグルを bot 再起動なしで反映できる (OFF の間は handle が即 return)。
  const reactionWorkflow = new (getRwf().ReactionWorkflowRunner)({
    onDispatched: (input, action) => {
      if (input.platform === "discord") companyPinSharing.workflow(action, input.shareSource);
    },
    // 別アカウントの専用設定フォルダ方式へ移すまで headless 実行は止める (reaction-workflow-headless-gate.ts)。
    runHeadless: suspendedReactionHeadless,
    emitInject: emitSessionInject,
    contextReport: async (sessionId) => {
      const session = await deps.sessionsRepo.findSession(sessionId);
      if (!session) throw new Error("session_not_found");
      return await buildContextReport(session);
    },
    workspaceRoot: deps.resolveWorkspaceRoot?.() || deps.workspaceRoot || process.cwd(),
    workspaceRoots: deps.resolveWorkspaceRoots?.(),
    // 安全弁 (設定 GUI) と ワークフロー有効化フラグ (workflow.reaction) の AND。
    // どちらも都度解決なので、 どちらを切っても再起動なしで止まる。
    enabled: () => reactionWorkflowEnabled(),
    customMappings: deps.resolveReactionMappings,
    // リアクションは誰でも押せるが、 中身が spawn / merge を要求するならここで役職を問う。
    hasCapability: deps.hasStaffCapability,
    // 本社限定アクション (Memoria 記録系の既定 + 設定 GUI) を子会社 runtime で遮断する。
    subsidiary: Boolean(deps.subsidiary),
    resolveActionPolicies: deps.resolveReactionActionPolicies,
    // 「絵文字 → スキル」エントリ (設計 §10.2 C-9) の解決口。
    skills: deps.skillCatalog,
    domainReviewEnabled: deps.resolveDomainReviewEnabled,
    // 📋 list-local-prs / 📮 submit-pr / 🔀 merge-pr の実体 (Revisor local PR)。
    prOperations: deps.prOperations,
    // 👈 🙏 の PowerShell 実行は本社 runtime だけ (子会社 runtime には渡さない)。
    ...(!deps.subsidiary && deps.powerShell ? { powerShell: deps.powerShell } : {}),
    log,
  });
  const measuredHandleIngressMessage = instrumentDiscord("ingressMessage", handleIngressMessage);
  const ingressDirectorRepo = new DirectorRepo(deps.dbPort);
  const teamsRepo = new TeamsRepo(deps.dbPort);
  const goalDeliveryStore = createGoalDeliveryStore(deps.dbPort);
  // 自社のチームの写し。 同期の振り分けは写しを、 await できる所は ownsNow を使う。
  const teamOwnership = createTeamOwnershipSnapshot(teamsRepo, subsidiaryId);
  const teamOwnedByRuntime = (teamId: string | null | undefined): boolean => teamOwnership.owns(teamId);
  // 部署 (spec/feature/departments.md §9)。 論理 runtime は自社所有の部署だけを扱う。
  const departmentsRepo = new DepartmentsRepo(deps.dbPort);
  const useCasesRepo = new UseCasesRepo(deps.dbPort);
  const requesterProfilesRepo = new RequesterProfilesRepo(deps.dbPort);
  // プライベート相談 (tech-consultation.md §4)。 閲覧者は社員名簿から決める。 子会社 Bot は、 その会社の
  // プロジェクトを持たない相談部署だけを受ける (§6)。
  // 「プライベート」カテゴリ (相談と報告用で共通、 private-channels.md §1)。 統合前の相談カテゴリのキーも読む。
  const privateCategoryStore = {
    categoryId: () => configRepo.get(PRIVATE_CATEGORY_KEY) ?? configRepo.get(LEGACY_PRIVATE_CATEGORY_KEY),
    setCategoryId: (id: string) => configRepo.set(PRIVATE_CATEGORY_KEY, id),
  };
  const privateConsultationsRepo = new PrivateConsultationsRepo(deps.dbPort);
  // 報告用のプライベートチャンネル (private-channels.md §3)。 本社 runtime だけが作る (guild の ready 後に用意)。
  const privateChannelsRepo = new PrivateChannelsRepo(deps.dbPort);
  let privateChannelProvisioner: PrivateChannelProvisioner | null = null;
  const consultationPublicationsRepo = new ConsultationPublicationsRepo(deps.dbPort);
  const staffRepo = new StaffRepo(deps.dbPort);
  const autoLoop = subsidiaryId ? undefined : {
    repository: new AutoLoopRepository(deps.dbPort),
    projects: projectCodesRepo,
    listCategories: deps.listAutoLoopCategories,
    // 自動ループの管理と、 その質問への回答は持ち主だけ (session_control)。
    canManage: (userId: string) => deps.hasStaffCapability?.(userId, "session_control") === true,
  };
  /** プロジェクトを持たない相談部署か (tech-consultation.md §6)。 壊れた設定は false (受けない)。 */
  const isDepartmentProjectlessConsult = async (department: DepartmentRow): Promise<boolean> => {
    let projects: readonly string[];
    try {
      projects = parseDepartmentSettings(department.settings_json).projects;
    } catch {
      return false;
    }
    const useCase = department.use_case_id ? await useCasesRepo.find(department.use_case_id) : null;
    return isProjectlessConsultDepartment({ projects, useCase });
  };
  /** プロジェクトを持たない相談部署に所属するセッションか。 部署が見つからない・壊れた設定は false。 */
  const isProjectlessConsultSession = async (sessionId: string): Promise<boolean> => {
    const departmentId = (await deps.sessionsRepo.findSession(sessionId))?.department_id;
    const department = departmentId ? await departmentsRepo.find(departmentId) : null;
    return department ? await isDepartmentProjectlessConsult(department) : false;
  };
  /** 相談の権限者になりうる名簿の人 (管理職以上)。 部署ごとの最低役職はサービスがさらに絞る。 */
  const approverRosterIds = async (minRole: "manager" | "executive" = "manager"): Promise<string[]> => (await staffRepo.list({ platform: "discord" }))
    .filter((member) => roleAtLeast(member.role, minRole))
    .map((member) => member.platform_user_id);
  const hideoutRepo = new HideoutRepo(deps.dbPort);
  // 受信の振り分けは隠れ家の部屋かを同期で決めるので、 写しを読み終えてから受信を始める。
  // 別プロセス (core と chat-worker) が作った部屋は間隔の読み直しで拾う。
  await hideoutRepo.ready;
  let stopHideoutRefresh: (() => Promise<void>) | undefined = hideoutRepo.startRefresh((message) => log.warn(message));
  const hideoutService = new HideoutService(hideoutRepo, id => log.warn(`hideout recovery incomplete request=${id}`));
  const hideoutChannelPort = (guild: Guild) => hideoutDiscord(guild, {
    categoryStore: {
      categoryId: () => configRepo.get(HIDEOUT_CATEGORY_KEY),
      setCategoryId: id => configRepo.set(HIDEOUT_CATEGORY_KEY, id),
    },
    rosterIds: async () => {
      const departments: DepartmentRow[] = [];
      for (const department of await departmentsRepo.listForOrganization(subsidiaryId ?? null)) {
        if (!subsidiaryId || await isDepartmentProjectlessConsult(department)) departments.push(department);
      }
      return await approverRosterIds(hideoutApproverRole(departments));
    },
    log,
  });
  const privateConsultations = new PrivateConsultationService({
    store: privateConsultationsRepo,
    department: (id) => departmentsRepo.find(id),
    approvers: (minRole) => approverRosterIds(minRole),
    canLaunch: (userId) => deps.isLaunchUserAllowed?.(userId) === true,
    isProjectless: (department) => isDepartmentProjectlessConsult(department),
  });
  // 相談の後始末 (tech-consultation.md §7): セッション終了・24 時間で閉じ、 共有を問い、 答えが出たらチャンネルを削除する。
  const consultationClosure = createConsultationClosure({
    consultations: privateConsultationsRepo,
    publications: consultationPublicationsRepo,
    sessionMessages: new SessionMessagesRepo(deps.dbPort),
    callConcordia: (method, path, body) => callConcordia(deps.concordiaUrl, method, path, body),
    runHeadless: (prompt, opts) => deps.runHeadless(prompt, opts),
    confidentialTermsPath: process.env.CONCORDIA_CONFIDENTIAL_TERMS_FILE?.trim()
      || join(workspaceRoots[0] ?? process.cwd(), ".claude", "state", "confidential-terms.json"),
    projectNames: () => projectCodesRepo.list().map((row) => row.project),
    guild: () => activeGuild,
    log,
  });
  // 公開候補 (tech-consultation.md §5)。 依頼はセッションへの inject、 判断は Cc の API (Tabula の秘密は Cc 本体だけが持つ)。
  // 子会社では出さない (§6: 公開は本社の知見共有の面。 相談セッションはシェルも持たない)。
  const headOfficePublication: Pick<ConsultCommandDeps, "requestProposal" | "publication"> = subsidiaryId ? {} : {
    requestProposal: async ({ sessionId, actorUserId, actorLabel }) => {
      const result = await callConcordia<{ ok: boolean }>(deps.concordiaUrl, "POST", `/v1/sessions/${encodeURIComponent(sessionId)}/inject`, {
        text: buildProposalRequest({ sessionId, concordiaUrl: deps.concordiaUrl }),
        source: `discord:${actorUserId}:consult-wrap`,
        author_label: actorLabel,
      });
      return "error" in result ? { ok: false, error: result.error } : { ok: true };
    },
    publication: {
      findPublication: (id) => consultationPublicationsRepo.find(id),
      decide: async ({ publicationId, decision, actorUserId, editedSummary }) => {
        const result = await callConcordia<{ publication: ConsultationPublicationRow }>(
          deps.concordiaUrl,
          "POST",
          `/v1/consultations/publications/${encodeURIComponent(publicationId)}/${decision}`,
          { actor_user_id: actorUserId, ...(editedSummary !== undefined ? { edited_summary: editedSummary } : {}) },
        );
        return "error" in result ? { ok: false, error: result.error } : { ok: true, publication: result.publication };
      },
      // 答えが出たら相談の後始末を終える (チャンネル削除、 §7)。
      onDecided: (publication) => consultationClosure.onShareDecided(publication.consultation_id),
      log,
    },
  };
  const consultDeps: ConsultCommandDeps = {
    service: privateConsultations,
    store: privateConsultationsRepo,
    runtimeSubsidiaryId: subsidiaryId ?? null,
    categoryStore: privateCategoryStore,
    // 社員名簿は会社の所属を持たないので、 閲覧者 (とメンション) はその guild に在籍する権限者だけにする
    // (staff-roster.md §9)。 居ない人の overwrite はチャンネル作成ごと失敗させる。
    viewerCandidates: async (guild: Guild) => guildMemberIds(guild, await approverRosterIds()),
    spawn: async ({ consultation, intake, guildId, channelId, requesterDisplayName }) => {
      const result = await callConcordia<{ ok: boolean }>(deps.concordiaUrl, "POST", "/v1/admin/spawn-session", {
        prompt: privateConsultPrompt(intake),
        department: consultation.department_id,
        subsidiary_id: consultation.subsidiary_id,
        consultation_intake: { ...intake, source: "modal" },
        requester_discord_user_id: consultation.requester_user_id,
        ...(requesterDisplayName ? { requester_display_name: requesterDisplayName } : {}),
        source_discord_guild_id: guildId,
        source_discord_channel_id: channelId,
        // 受付が確かめた依頼者を控えで渡す (相談 API の起動は控えの中身だけを使う)。
        ...(await consultIntakeVoucher({
          requesterId: consultation.requester_user_id, subsidiaryId: consultation.subsidiary_id, guildId, channelId,
        })),
      });
      return "error" in result ? { ok: false, error: result.error } : { ok: true };
    },
    privateDepartments: async () => {
      const candidates: Array<{ id: string; name: string }> = [];
      for (const department of await departmentsRepo.listForOrganization(subsidiaryId ?? null)) {
        try {
          if (!parseDepartmentSettings(department.settings_json).private.enabled) continue;
        } catch {
          // 設定が壊れた部署は候補に出さない (受付側でも department_settings_invalid で止まる)。
          continue;
        }
        if (!subsidiaryId || await isDepartmentProjectlessConsult(department)) {
          candidates.push({ id: department.id, name: department.name });
        }
      }
      return candidates;
    },
    requesterDefaults: async (userId) => {
      const profile = await requesterProfilesRepo.find({ subsidiary_id: subsidiaryId ?? null, platform: "discord", platform_user_id: userId });
      return profile ? { skill_level: profile.skill_level, role_title: profile.role_title } : null;
    },
    memberRoleTitle: async (departmentId, member) => {
      const department = await departmentsRepo.find(departmentId);
      if (!department || department.subsidiary_id !== (subsidiaryId ?? null)) return null;
      return consultRoleTitleOfMember(member, departmentConsultRoles(department));
    },
    ...headOfficePublication,
    // ファイル受け渡し (tech-consultation.md §6.4)。 Drive の鍵は Cc 本体だけが持つので Cc の API を呼ぶ。 子会社の相談窓口でも使う。
    drive: {
      findByChannel: (channelId) => privateConsultationsRepo.findByChannel(channelId),
      guide: async ({ consultationId, actorUserId }) => {
        const result = await callConcordia<{ service_account_email: string }>(
          deps.concordiaUrl, "POST", `/v1/consultations/${encodeURIComponent(consultationId)}/drive/guide`,
          { actor_user_id: actorUserId },
        );
        return "error" in result ? { ok: false, error: result.error } : { ok: true, serviceAccountEmail: result.service_account_email };
      },
      link: async ({ consultationId, actorUserId, folder }) => {
        const result = await callConcordia<{ folder_url: string; relinked: boolean }>(
          deps.concordiaUrl, "POST", `/v1/consultations/${encodeURIComponent(consultationId)}/drive/link`,
          { actor_user_id: actorUserId, folder },
        );
        return "error" in result ? { ok: false, error: result.error } : { ok: true, folderUrl: result.folder_url, relinked: result.relinked };
      },
      sync: async ({ consultationId, actorUserId }) => {
        const result = await callConcordia<{ folder_url: string } & Pick<DriveSyncResult, "imported" | "delivered" | "skipped">>(
          deps.concordiaUrl, "POST", `/v1/consultations/${encodeURIComponent(consultationId)}/drive/sync`,
          { actor_user_id: actorUserId },
        );
        return "error" in result
          ? { ok: false, error: result.error }
          : { ok: true, folderUrl: result.folder_url, imported: result.imported, delivered: result.delivered, skipped: result.skipped };
      },
      notifySession: async ({ sessionId, text, actorUserId, actorLabel }) => {
        await callConcordia(deps.concordiaUrl, "POST", `/v1/sessions/${encodeURIComponent(sessionId)}/inject`, {
          text,
          source: `discord:${actorUserId}:consult-files`,
          author_label: actorLabel,
        });
      },
    },
    log,
  };
  // バグバウンティの報告 (bug-bounty.md §3)。 受付は Cc の API (台帳へ書いてから応答) を通す。
  // 子会社 Bot は自社を操作者の所属として渡し、 補完もその会社の関係プロジェクトに絞る。
  const bountyReportersRepo = new BountyReportersRepo(deps.dbPort);
  const bountyDeps = createBountyFlowDeps({
    runtimeSubsidiaryId: subsidiaryId ?? null,
    callConcordia: (method, path, body, headers) => callConcordia(deps.concordiaUrl, method, path, body, undefined, headers),
    // Cc が起動時に作る内部トークン (CC-BOUNTY-INV-10)。 Bot は同じ作業ディレクトリのファイルを読む。
    operatorToken: () => readBountyOperatorToken(),
    registeredProjects: () => projectCodesRepo.list().map((row) => ({ code: row.code, project: row.project })),
    companyProjects: () => (deps.subsidiary ? deps.subsidiary.resolveProjects() : null),
    publicNameOf: async (userId) => (await bountyReportersRepo.findByKey({
      subsidiary_id: subsidiaryId ?? null, platform: "discord", platform_user_id: userId,
    }))?.public_name ?? null,
    log,
  });
  /** セッションの終了・消失で相談を閉じる (チャンネルの lock は session-channel.ts が行う)。 */
  const closePrivateConsultationOf = async (sessionId: string): Promise<void> => {
    const consultation = await privateConsultationsRepo.findBySession(sessionId);
    if (!consultation) return;
    // 閉じて後始末 (共有の問い・チャンネル削除) を始める (tech-consultation.md §7)。
    void consultationClosure.closeConsultation(consultation.id)
      .catch((error) => log.warn(`consultation closure failed consultation=${consultation.id}: ${(error as Error).message}`));
  };
  const departmentForumContext = async (forumId: string): Promise<ForumSpawnDepartment | null> => {
    const department = await departmentsRepo.findByForumId(forumId);
    if (!department || department.subsidiary_id !== subsidiaryId || department.is_default === 1) return null;
    let projects: string[] = [];
    let hasLaunchDefault = false;
    try {
      const settings = parseDepartmentSettings(department.settings_json);
      projects = settings.projects;
      hasLaunchDefault = Boolean(settings.launch.template || settings.launch.provider);
    } catch {
      // 壊れた設定の部署は Cc 側の起動が department_settings_invalid で止める。 ここでは
      // 聞き返しを減らす判断材料が無いものとして扱う。
      log.warn(`department settings unreadable department=${department.id}`);
    }
    // ユースケースが事前ヒアリングを使うなら、 回答の前提が揃うまで起動しない (tech-consultation.md §3)。
    const useCase = department.use_case_id ? await useCasesRepo.find(department.use_case_id) : null;
    const intake = useCase !== null && useCase.archived_at === null && useCase.intake_enabled === 1;
    // 子会社でもプロジェクト無しで起動できる相談部署か (tech-consultation.md §6)。
    const projectless = isProjectlessConsultDepartment({ projects, useCase });
    return {
      // 相談部署はモデルを聞き返さない。 Cc が相談者の職種から選ぶ (tech-consultation.md §6)。
      id: department.id, name: department.name, projects, hasLaunchDefault: hasLaunchDefault || projectless,
      archived: department.archived_at !== null, intake, projectless,
    };
  };
  // セッションのスレッド置き場: チームの面 → 部署のフォーラム → 既定 (Session フォーラム)。
  const sessionDepartmentForumId = async (sessionId: string, fallbackForumId: string): Promise<string> => {
    const departmentId = (await deps.sessionsRepo.findSession(sessionId))?.department_id ?? null;
    const department = departmentId ? await departmentsRepo.find(departmentId) : null;
    return departmentSessionForumId(department, subsidiaryId ?? null, fallbackForumId);
  };
  // 部署の出力方針 (departments.md §9.4)。 全体設定は既定で出す項目なので true を渡す。
  const sessionOutputEnabled = async (sessionId: string, item: DepartmentOutputItem): Promise<boolean> => isOutputEnabled(
    await resolveSessionOutputMode({
      departmentIdentity: (id) => departmentsRepo.find(id),
      sessionDepartmentId: async (id) => (await deps.sessionsRepo.findSession(id))?.department_id ?? null,
      departmentSettingsJson: async (id) => (await departmentsRepo.find(id))?.settings_json ?? null,
      onBrokenSettings: (id) => log.warn(`department output policy unreadable department=${id}`),
    }, sessionId, item),
    true,
  );
  // 状態カード: 進捗と状態は Discord に出さない。部署の on より優先し、次の更新で既存カードを取り下げる。
  const upsertStatusCardForSession = async (
    ...args: Parameters<typeof upsertSessionStatusCard>
  ): Promise<void> => {
    const [cardDeps, sessionId] = args;
    if (deliverProgressStatusToDiscord() && await sessionOutputEnabled(sessionId, "status_card")) {
      await upsertSessionStatusCard(...args);
      return;
    }
    await deleteSessionStatusCard({ guild: cardDeps.guild, configRepo: cardDeps.configRepo, log: cardDeps.log }, sessionId);
  };
  const provisionDepartmentForum = async (guild: Guild, department: DepartmentRow): Promise<void> => {
    if (!needsDepartmentForum(department, subsidiaryId ?? null)) return;
    await ensureDepartmentForum({
      guild,
      department,
      store: {
        categoryId: () => configRepo.get("department_category_id"),
        setCategoryId: (id) => configRepo.set("department_category_id", id),
        setForumId: (departmentId, forumId) => departmentsRepo.setDiscordForum(departmentId, forumId),
      },
    });
  };
  // `/spawn` の task 候補 (Memoria の未完了タスク)。 Memoria が落ちていても spawn は
  // 続けられるよう、 補完側でキャッシュと失敗吸収を行う。
  const spawnTaskSource = new MemoriaClient({ timeoutMs: AUTOCOMPLETE_MEMORIA_TIMEOUT_MS });
  // チーム面ルーティング (team-card-routing.ts): セッションの team_id からカード種別の
  // 投稿先チャンネルを引く。会社所有権が一致しない team は別 guild へ漏らさない。
  const teamCardChannelForSession = async (sessionId: string, kind: TeamCardKind): Promise<string | null> => {
    const teamId = (await deps.sessionsRepo.findSession(sessionId))?.team_id ?? null;
    if (!teamId || !await teamOwnership.ownsNow(teamId)) return null;
    return resolveTeamCardChannel(teamsRepo, teamId, kind);
  };
  // セッション終了時のチームコスト報告 (旧 teams.md §2) は撤去した。 残量・費用は Discord/Slack に投稿せず、
  // Concordia の WebUI (チームのコスト画面) で見る (neco 決定 2026-12-06)。
  /**
   * 既に貼ってあるカードを差し替える。 消えている / 権限が無い場合は false を返し、
   * 呼び出し側が貼り直しへ落ちる。
   */
  const editTeamSurfaceMessage = async (
    guild: Guild,
    at: { channelId: string; messageId: string },
    payload: Parameters<TextChannel["send"]>[0],
  ): Promise<boolean> => {
    try {
      const channel = await guild.channels.fetch(at.channelId);
      if (channel?.type !== ChannelType.GuildText) return false;
      const message = await channel.messages.fetch(at.messageId);
      await message.edit(payload as Parameters<typeof message.edit>[0]);
      return true;
    } catch {
      return false;
    }
  };
  /**
   * カードをチーム面へ投稿する。 投稿済みなら message id を、 チーム未設定 / 面欠落 /
   * チャンネル取得失敗なら null を返す — 呼び出し側が現行チャンネルへフォールバックする。
   */
  const postToTeamSurface = async (
    guild: Guild,
    channelId: string | null,
    payload: Parameters<TextChannel["send"]>[0],
  ): Promise<string | null> => {
    if (!channelId) return null;
    const channel = await guild.channels.fetch(channelId).catch(() => null);
    if (channel?.type !== ChannelType.GuildText) return null;
    const sent = await channel.send(payload);
    return sent.id;
  };
  const directorStatusCardUpdates = new Map<string, Promise<void>>();
  const updateDirectorStatusCard = async (guild: Guild, caseId: string): Promise<void> => {
    const directorCase = await ingressDirectorRepo.findCase(caseId);
    if (!directorCase) return;
    const teamId = directorCase.team_id;
    if (!teamId || !await teamOwnership.ownsNow(teamId)) return;
    const channelId = await resolveTeamCardChannel(teamsRepo, teamId, "director-plan");
    if (!channelId) return;

    const card = renderCaseStatusCard({
      case: directorCase,
      steps: await ingressDirectorRepo.listSteps(caseId),
    });
    const payload = { content: card.content, allowedMentions: { parse: [] as never[] } };
    const remembered = await ingressDirectorRepo.findStatusCard(caseId);
    if (remembered?.channelId === channelId) {
      const edited = await editTeamSurfaceMessage(guild, remembered, payload);
      if (edited) return;
    }
    if (remembered) await ingressDirectorRepo.rememberStatusCard(caseId, null);
    const messageId = await postToTeamSurface(guild, channelId, payload);
    if (messageId) await ingressDirectorRepo.rememberStatusCard(caseId, { channelId, messageId });
  };
  const queueDirectorStatusCardUpdate = (guild: Guild, caseId: string): void => {
    // 同じ case の連続遷移を直列化する。並行 send が両方「未投稿」を読むとカードが重複する。
    const pending = (directorStatusCardUpdates.get(caseId) ?? Promise.resolve())
      .then(() => updateDirectorStatusCard(guild, caseId));
    const tracked = pending.catch((error: unknown) => {
      log.warn(`director status card failed: ${(error as Error).message}`);
    });
    directorStatusCardUpdates.set(caseId, tracked);
    void tracked.finally(() => {
      if (directorStatusCardUpdates.get(caseId) === tracked) directorStatusCardUpdates.delete(caseId);
    });
  };
  const measuredHandleReactionAdd = instrumentDiscord("reactionAdd", handleReactionAdd);
  const measuredHandleReactionRemove = instrumentDiscord("reactionRemove", handleReactionRemove);
  const measuredDispatchInteraction = instrumentDiscord("dispatchInteraction", dispatchInteraction);

  let layout: DiscordConfigSnapshot | null = null;
  const companyPinSharing = new CompanyPinSharing({
    client, config: configRepo, log,
    target: () => layout ? { guildId: layout.guildId, channelId: layout.metaChannels.chitchat } : null,
    isStopped: () => gatewayClosed || stopping,
    isPrivateOrForeign: async (channelId) => {
      if (await privateConsultationsRepo.findByChannel(channelId)) return true;
      const channel = client.channels.cache.get(channelId);
      if (isHideoutChannel(hideoutRepo, env.guildId ?? null, channel ?? null)) return true;
      const privateCategoryId = privateCategoryStore.categoryId();
      if (privateCategoryId && channel && "parentId" in channel && channel.parentId === privateCategoryId) return true;
      const session = await sessionChannelsRepo.findByChannelId(channelId);
      if (!session) return false;
      const state = await deps.readModel.getSessionRelayState(session.session_id);
      return !state || (state.subsidiaryId ?? null) !== subsidiaryId;
    },
  });
  let webhooks: WebhookPool | null = null;
  let activeGuild: Guild | null = null;
  let unsubscribe: (() => void) | null = null;
  /**
   * webhook 投稿を pin する (best-effort)。 webhook client は pin API を持たないので
   * Bot 権限で channel → message を引き直す。 権限不足や message 消失では false を返す。
   */
  const pinChannelMessage = async (channelId: string, messageId: string): Promise<boolean> => {
    const guild = activeGuild;
    if (!guild) return false;
    try {
      const channel = await guild.channels.fetch(channelId);
      if (!channel?.isTextBased()) return false;
      const message = await channel.messages.fetch(messageId);
      await message.pin();
      return true;
    } catch {
      return false;
    }
  };
  /** pinChannelMessage の逆。 消えた message や権限不足は false (best-effort)。 */
  const unpinChannelMessage = async (channelId: string, messageId: string): Promise<boolean> => {
    const guild = activeGuild;
    if (!guild) return false;
    try {
      const channel = await guild.channels.fetch(channelId);
      if (!channel?.isTextBased()) return false;
      const message = await channel.messages.fetch(messageId);
      await message.unpin();
      return true;
    } catch {
      return false;
    }
  };
  let phaseTitleSync: ReturnType<typeof startForumPhaseTitleSync> | null = null;
  let choresDiscord: ChoresDiscord | null = null;
  let deskDiscord: DeskDiscord | null = null;
  let cloudObservationForum: ReturnType<typeof startCloudForum> | null = null;
  let humanRequestDiscord: HumanRequestDiscord | null = null;
  let managementDiscord: ManagementDiscord | null = null;
  let sprintDialoguesDiscord: SprintDialoguesDiscord | null = null;
  let teamDiscussionFacilitation: ReturnType<typeof startTeamDiscussionFacilitation> | undefined;
  let teamDiscussionAnswers: ReturnType<typeof discordDiscussionAnswers> | undefined;
  let dailyGoalDiscord: DailyGoalDiscord | null = null;
  let autoLoopDiscord: ReturnType<typeof startAutoLoopDiscord> | null = null;
  let triageDiscord: ReturnType<typeof startTriageDiscord> | null = null;
  let controlChannelDiscord: ControlChannelDiscord | null = null;
  const readWorkPhase = async (sessionId: string) => {
    const session = await deps.sessionsRepo.findSession(sessionId);
    return session ? readSessionWorkPhase(session).phase : "unknown" as const;
  };
  let monitorTimer: ReturnType<typeof setInterval> | null = null;
  let relayStallTimer: ReturnType<typeof setInterval> | null = null;
  let serviceStatusDiscord: ReturnType<typeof startServiceStatusDiscord> | null = null;
  let prQueueTimer: ReturnType<typeof setInterval> | null = null;
  let reconcileTimer: ReturnType<typeof setInterval> | null = null;
  let forumReconcileTimer: ReturnType<typeof setInterval> | null = null;
  let testForumTimer: ReturnType<typeof setInterval> | null = null;
  let consultClosureTimer: ReturnType<typeof setInterval> | null = null;
  let commandRegistrationWatch: CommandRegistrationWatchHandle | null = null;
  let reactionListenerTimer: ReturnType<typeof setInterval> | null = null;
  let staleChannelTimer: ReturnType<typeof setInterval> | null = null;
  let stopping = false;
  /**
   * 相談のセッション (技術相談フォーラムのスレッド・プライベート相談のチャンネル)。 タイトル (スレッド名・
   * チャンネル名) を変えない (2026-10-06 neco 指示「相談チャンネルはタイトルを変えないでほしい」)。
   */
  const isConsultationSession = async (sessionId: string): Promise<boolean> =>
    await isPublicConsultTitleSession(sessionId) || Boolean(await privateConsultationsRepo.findBySession(sessionId));
  const isPublicConsultTitleSession = async (sessionId: string): Promise<boolean> => {
    const row = await sessionChannelsRepo.findBySessionId(sessionId);
    const session = await deps.sessionsRepo.findSession(sessionId);
    const department = session?.department_id ? await departmentsRepo.find(session.department_id) : null;
    const useCase = department?.use_case_id ? await useCasesRepo.find(department.use_case_id) : null;
    return publicConsultationTitleEligible({ thread: row?.channel_kind === "thread",
      departmentActive: department?.archived_at === null, useCaseActive: useCase?.archived_at === null,
      intakeEnabled: useCase?.intake_enabled === 1, organizationMatches: Boolean(department && department.subsidiary_id === (subsidiaryId ?? null)),
      privateConsultation: Boolean(await privateConsultationsRepo.findBySession(sessionId)) });
  };
  /** この Bot インスタンスが連合 egress ポートを握っているか (本社ランタイムのみ true)。 */
  let federationEgressRegistered = false;
  let federationMirrorRegistered = false;
  let domainReviewPosterRegistered = false;
  let gatewayClosed = false;
  let reconcileRunning = false;
  const clientListenerCleanup: Array<() => void> = [];
  // 保留中の入力は発言が無くても期限で刈る。 Bot を止めたら刈りも止める。
  const heldInputSweep = setInterval(() => heldInputs.sweep(), HELD_INPUT_SWEEP_INTERVAL_MS);
  heldInputSweep.unref?.();
  clientListenerCleanup.push(() => clearInterval(heldInputSweep));
  // 自社のチームの写しを起動時に読み、 以後は一定間隔で読み直す。 読み直しが走っている間は次の回を飛ばす。
  let teamOwnershipRefreshing = false;
  const refreshTeamOwnership = async (): Promise<void> => {
    if (teamOwnershipRefreshing) return;
    teamOwnershipRefreshing = true;
    try {
      await teamOwnership.refresh();
    } catch (error) {
      log.warn(`team ownership refresh failed: ${(error as Error).message}`);
    } finally {
      teamOwnershipRefreshing = false;
    }
  };
  await refreshTeamOwnership();
  if (chatRelaySurface) {
    await sessionChannelIds.refresh();
    const sessionChannelIdsTimer = setInterval(() => { void sessionChannelIds.refresh(); }, SESSION_CHANNEL_IDS_REFRESH_MS);
    sessionChannelIdsTimer.unref?.();
    clientListenerCleanup.push(() => clearInterval(sessionChannelIdsTimer));
  }
  const teamOwnershipTimer = setInterval(() => { void refreshTeamOwnership(); }, TEAM_OWNERSHIP_REFRESH_MS);
  teamOwnershipTimer.unref?.();
  clientListenerCleanup.push(() => clearInterval(teamOwnershipTimer));
  const detachClientListeners = (): void => {
    pushWarning?.stop();
    for (const detach of clientListenerCleanup.splice(0).reverse()) detach();
    client.off(Events.MessageReactionAdd, onMessageReactionAdd);
    client.off(Events.MessageReactionRemove, onMessageReactionRemove);
    reactionListenersAttached = false;
  };
  const backgroundTimers = new Set<ReturnType<typeof setTimeout>>();
  // pr.changed event で即時再描画するための closure (ClientReady でセット).
  let prQueueRefresh: (() => void) | null = null;
  // team.created / team.changed でチーム管理パネルを即時再描画する closure (ClientReady でセット).
  let teamAdminRefresh: (() => void) | null = null;
  let teamAdminRefreshQueue = Promise.resolve();
  // 名簿変更が連続しても古い同期が後勝ちしないよう、bot 単位で直列化する。
  let managementAccessSyncQueue = Promise.resolve();
  let testForumRefresh: ((reason: string) => Promise<void>) | null = null;
  // Vestigium 監視は error.reported を Web / 本社ランタイムへ流すため維持する。
  // Discord errors チャンネルへの poster は意図的に持たない。
  let errorMonitor: ErrorMonitorHandle | null = null;
  let channelWorkState: ChannelWorkState | null = null;
  let workingPost: WorkingPost | null = null;
  /**
   * コンテキスト使用量の 1 行を組む。 推定できなければ null (数字を作らない)。
   *
   * transcript を読むので I/O を伴う。 呼ぶのは「アイドルへ落ちた瞬間」と
   * 「10 分の自動確認」だけで、 ターンごとには呼ばない。
   */
  const contextUsageLine = async (sessionId: string): Promise<string | null> => {
    // 部署の出力方針でコンテキストサイズを出さない (技術相談課、 departments.md §9.4)。
    if (!await sessionOutputEnabled(sessionId, "context_usage")) return null;
    try {
      const session = await deps.sessionsRepo.findSession(sessionId);
      if (!session) return null;
      const usage = await readContextUsage(session);
      return usage ? formatContextUsageLine(usage) : null;
    } catch {
      // 通知は best-effort。 transcript が読めなくても本筋を止めない。
      return null;
    }
  };
  /** セッションチャンネルへコンテキスト使用量を流す (best-effort)。 */
  const postContextUsage = async (sessionId: string): Promise<void> => {
    if (gatewayClosed || stopping || !webhooks) return;
    const line = await contextUsageLine(sessionId);
    if (!line) return;
    const client = await webhooks.getForSession(sessionId);
    if (!client) return;
    await webhooks.send(client, {
      content: line,
      username: "Concordia コンテキスト",
      // `parse: []` で everyone / role / user の解決を一括で止める。 `users: []` だけだと
      // everyone と role は既定解決のまま残るので、 他の投稿経路と同じ形に揃える。
      allowedMentions: { parse: [] },
    });
  };
  /** 直近でコンテキスト使用量を流したセッション (連続する最終応答で積み上げない)。 */
  const lastContextPostAt = new Map<string, number>();
  const CONTEXT_POST_COOLDOWN_MS = 60_000;
  /**
   * セッションが終わったら cooldown の記録も捨てる。 bot は常駐なので、 残すと
   * 見たセッションの数だけ Map が伸び続ける。
   */
  const forgetContextPostState = (sessionId: string): void => {
    lastContextPostAt.delete(sessionId);
  };
  const onSessionMessagePosted = (input: {
    sessionId: string;
    completion: boolean;
    turnEnd: boolean;
  }): void => {
    if (classifySessionMessageWorkSignal(input) === "idle") channelWorkState?.noteCompletion(input.sessionId);
    else channelWorkState?.noteProgress(input.sessionId);
    // アイドル通知の契機は **セッション自身のターン終了** (assistant / summary)。
    // completion は delegation の task カード専用で、 セッションの応答では鳴らない
    // (最初の実装はこちらに繋いでいて、 実測でほぼ発火しなかった)。
    if (!input.turnEnd) return;
    const now = Date.now();
    const last = lastContextPostAt.get(input.sessionId) ?? 0;
    // 1 ターンで assistant と summary が続けて出ることがある。 短い間隔の連投は 1 本に畳む。
    if (now - last < CONTEXT_POST_COOLDOWN_MS) return;
    lastContextPostAt.set(input.sessionId, now);
    void postContextUsage(input.sessionId).catch(() => {
      /* best-effort — 通知失敗で投稿経路を壊さない */
    });
  };
  const readPositiveIntEnv = (name: string, fallback: number, min = 1): number => {
    const raw = Number(process.env[name] ?? "");
    if (!Number.isFinite(raw) || raw <= 0) return Math.max(min, fallback);
    return Math.max(min, Math.floor(raw));
  };
  const readOptionalIntEnv = (name: string, fallback: number, min = 1): number => {
    const rawValue = process.env[name];
    if (rawValue == null || rawValue.trim() === "") return Math.max(0, fallback);
    const raw = Number(rawValue);
    if (!Number.isFinite(raw)) return Math.max(0, fallback);
    if (raw <= 0) return 0;
    return Math.max(min, Math.floor(raw));
  };
  const runWithConcurrency = async <T>(items: T[], limit: number, task: (item: T) => Promise<void>): Promise<void> => {
    let next = 0;
    const workerCount = Math.min(Math.max(1, limit), items.length);
    const workers = Array.from({ length: workerCount }, async () => {
      while (!stopping) {
        const index = next;
        next += 1;
        if (index >= items.length) return;
        await task(items[index]!);
      }
    });
    await Promise.all(workers);
  };
  const scheduleBackground = (label: string, fn: () => Promise<void> | void, delayMs: number): void => {
    const timer = setTimeout(() => {
      backgroundTimers.delete(timer);
      if (stopping) return;
      Promise.resolve(fn()).catch((e) => log.warn(`${label} failed: ${(e as Error).message}`));
    }, delayMs);
    timer.unref?.();
    backgroundTimers.add(timer);
  };
  let stopArticleDelivery: (() => Promise<void>) | undefined;
  const clearRuntimeTimers = async (): Promise<void> => {
    const hideoutStopped = Promise.all([hideoutService.stop(), stopHideoutRefresh?.()]);
    stopHideoutRefresh = undefined;
    const deliveryStopped = stopArticleDelivery?.();
    stopArticleDelivery = undefined;
    const discussionStopped = teamDiscussionFacilitation?.stop();
    const discussionAnswersStopped = teamDiscussionAnswers?.stop();
    choresDiscord?.stopChores();
    choresDiscord = null;
    deskDiscord?.stop();
    deskDiscord = null;
    if (cloudObservationForum) {
      void cloudObservationForum.stop().catch(() => log.warn("cloud observation shutdown failed"));
      cloudObservationForum = null;
    }
    humanRequestDiscord?.stop();
    humanRequestDiscord = null;
    managementDiscord?.stop();
    managementDiscord = null;
    sprintDialoguesDiscord?.stop();
    sprintDialoguesDiscord = null;
    dailyGoalDiscord?.stop();
    dailyGoalDiscord = null;
    const autoLoopStopped = autoLoopDiscord?.stop();
    autoLoopDiscord = null;
    const triageStopped = triageDiscord?.stop();
    triageDiscord = null;
    controlChannelDiscord?.stop();
    controlChannelDiscord = null;
    deps.controlSession?.attachChannel(null);
    deps.agentInstructionEvents?.attach(null);
    phaseTitleSync?.stop();
    phaseTitleSync = null;
    for (const timer of backgroundTimers) clearTimeout(timer);
    backgroundTimers.clear();
    if (monitorTimer) { clearInterval(monitorTimer); monitorTimer = null; }
    if (relayStallTimer) { clearInterval(relayStallTimer); relayStallTimer = null; }
    void serviceStatusDiscord?.stop();
    serviceStatusDiscord = null;
    if (prQueueTimer) { clearInterval(prQueueTimer); prQueueTimer = null; }
    if (reconcileTimer) { clearInterval(reconcileTimer); reconcileTimer = null; }
    if (forumReconcileTimer) { clearInterval(forumReconcileTimer); forumReconcileTimer = null; }
    if (testForumTimer) { clearInterval(testForumTimer); testForumTimer = null; }
    if (consultClosureTimer) { clearInterval(consultClosureTimer); consultClosureTimer = null; }
    if (staleChannelTimer) { clearInterval(staleChannelTimer); staleChannelTimer = null; }
    if (reactionListenerTimer) { clearInterval(reactionListenerTimer); reactionListenerTimer = null; }
    if (commandRegistrationWatch) { commandRegistrationWatch.stop(); commandRegistrationWatch = null; }
    await discussionStopped;
    await discussionAnswersStopped;
    await deliveryStopped;
    await autoLoopStopped;
    await triageStopped;
    await hideoutStopped;
  };
  const stopAfterGatewayInstability = (status: string, error: string): void => {
    if (gatewayClosed || stopping) return;
    gatewayClosed = true;
    stopping = true;
    unsubscribe?.();
    unsubscribe = null;
    const timersStopped = clearRuntimeTimers();
    errorMonitor?.stop();
    errorMonitor = null;
    detachClientListeners();
    deps.onRuntimeState?.({ running: false, status, error });
    log.warn(`${status}: ${error}; stopped embedded Discord bot`);
    void timersStopped.finally(() => gatewayLease.release()).catch((e) => log.warn(`discord gateway shutdown failed: ${(e as Error).message}`));
  };

  let readyInitialization: Promise<void> | null = null;
  const initializeReady = instrumentDiscord("ready", async (c: Client<true>) => {
    log.info(`logged in as ${c.user.tag}`);
    try {
      const guild = await c.guilds.fetch(env.guildId!);
      activeGuild = guild;
      await guild.channels.fetch();
      void hideoutService.recover(hideoutChannelPort(guild), guild.id)
        .catch(() => log.warn(`hideout recovery stopped guild=${guild.id}`));
      layout = await ensureDiscordLayout(guild, configRepo, await resolveLayoutOpts());
      if (!subsidiaryId && process.env.CONCORDIA_CLOUD_OBSERVATION_ENABLED === "true") {
        await cloudObservationForum?.stop();
        // 開始できなくても Discord Bot 全体は止めない (クラウドフォーラムだけ無効にして warn を残す)。
        cloudObservationForum = tryStartCloudForum({ root: process.env.CONCORDIA_ARTIFACT_ROOT ?? "",
          guild, forumId: layout.cloudForumId ?? "", config: configRepo,
          allowed: userId => isSessionControlUserAllowed?.(userId) === true, warn: message => log.warn(message) });
      }
      await serviceStatusDiscord?.stop();
      const serviceStatusChannel = guild.channels.cache.get(layout.serviceStatusChannelId ?? "");
      if (serviceStatusChannel?.type === ChannelType.GuildText) {
        serviceStatusDiscord = startServiceStatusDiscord({ db: deps.dbPort, subsidiaryId: deps.subsidiary?.id ?? null,
          config: configRepo, channel: serviceStatusChannel, warn: (message) => log.warn(message) });
      }
      // 人間依頼チャンネルは本社・子会社とも自 guild に持つ。作れなくても Bot 起動は止めない。
      humanRequestDiscord?.stop();
      humanRequestDiscord = await startHumanRequestDiscord({ guild, config: configRepo, parentId: layout.statusCategoryId,
        sessionUrl: async (sessionId) => {
          const row = await sessionChannelsRepo.findBySessionId(sessionId);
          return row ? `https://discord.com/channels/${guild.id}/${row.channel_id}` : null;
        },
        allowed: isSessionControlUserAllowed, log,
        ...(deps.humanRequestDone && !subsidiaryId ? { onDone: deps.humanRequestDone } : {}),
      }).catch((error) => { log.warn(`human request channel unavailable: ${String(error)}`); return null; });
      if (!subsidiaryId) {
        privateChannelProvisioner = createPrivateChannelProvisioner({
          guild, repo: privateChannelsRepo, categoryStore: privateCategoryStore, log,
        });
        // 停止中に受け付けた依頼・途中で止まった作成を拾う。
        void privateChannelProvisioner.reconcile()
          .catch((error) => log.warn(`private channel reconcile failed: ${(error as Error).message}`));
      }
      if (!subsidiaryId) {
        await triageDiscord?.stop();
        triageDiscord = deps.actioTriage ? startTriageDiscord({
          ...deps.actioTriage, guild, questions: pendingQuestionsRepo, sessions: sessionChannelsRepo,
          channelId: () => configRepo.all().houkoku_channel_id ?? null, warn: log.warn,
        }) : null;
        await autoLoopDiscord?.stop();
        autoLoopDiscord = autoLoop ? startAutoLoopDiscord({
          guild, repository: autoLoop.repository, questions: pendingQuestionsRepo, sessions: sessionChannelsRepo,
          channelId: () => configRepo.all().houkoku_channel_id ?? null, warn: log.warn,
        }) : null;
        sprintDialoguesDiscord?.stop();
        sprintDialoguesDiscord = startSprintDialogues({ guild, db: deps.dbPort, parentId: layout.metaCategoryId,
          workspaceRoot: workspaceRoots[0] ?? process.cwd(), allowed: isSessionControlUserAllowed, reply: deps.runHeadless, log });
        choresDiscord?.stopChores();
        // 雑務課・cdgd管理・デイリーゴールはカテゴリを持たないチャンネル (2026-10-10 neco 指示)。
        choresDiscord = await startChoresDiscord({ guild, config: configRepo,
          baseUrl: deps.concordiaUrl, allowed: isSessionControlUserAllowed, log });
        // 雑務窓口のチャンネルを「依頼窓口」へ改名して引き継ぐ (Cc v5)。作れなくても Bot 起動は止めない。
        deskDiscord?.stop();
        deskDiscord = deps.requestDesk
          ? await startDeskDiscord({
            guild, config: configRepo, port: deps.requestDesk, allowed: isSessionControlUserAllowed, log,
            teamRequests: {
              teams: teamsRepo,
              projects: () => projectCodesRepo.list().map(row => ({ code: row.code, repoOrigin: row.repo_origin, repoPath: row.repo_path })),
              // 受付 (desk_requests) と作業の記録 (discord_config) を 1 つの書き込みのトランザクションで行う。
              transaction: write => kvConfigTransaction(deps.dbPort, write),
            },
          })
            .catch((error) => { log.warn(`request desk channel unavailable: ${String(error)}`); return null; })
          : null;
        dailyGoalDiscord?.stop();
        dailyGoalDiscord = deps.dailyGoals
          ? await startDailyGoalDiscord({ guild, config: configRepo, port: deps.dailyGoals, log })
            .catch((error) => { log.warn(`daily goal channel unavailable: ${String(error)}`); return null; })
          : null;
        // 管制チャンネルは ON の間だけ巡回が用意する (ここでは面を差し込むだけ)。
        controlChannelDiscord?.stop();
        controlChannelDiscord = deps.controlSession
          ? createControlChannelDiscord({ guild, config: configRepo, port: deps.controlSession,
            allowed: (userId) => isSessionControlUserAllowed?.(userId) === true, log })
          : null;
        deps.controlSession?.attachChannel(controlChannelDiscord);
        managementDiscord?.stop();
        managementDiscord = await startManagementDiscord({ guild, config: configRepo,
          baseUrl: deps.concordiaUrl, allowed: isSessionControlUserAllowed, log });
        // バグ報告はカテゴリを持たないチャンネル (2026-10-14 neco 指示「バグ報告はトップレベルで良い」)。
        await ensureBountyReportChannel({ guild, config: configRepo, log })
          .catch((error) => log.warn(`bounty report channel unavailable: ${String(error)}`));
        // 指令ブリッジの指令と回答を見る場所 (2026-11-23 neco 指示)。 カテゴリを持たないチャンネル。
        if (deps.agentInstructionEvents) {
          await ensureMuseInstructionsChannel({ guild, config: configRepo, log })
            .then((channel) => deps.agentInstructionEvents?.attach(createMuseInstructionsPoster(channel)))
            .catch((error) => log.warn(`muse instructions channel unavailable: ${String(error)}`));
        }
      }
      // 物理 Client は共有しても、各論理 runtime は自社所有チームだけを自 guild に作る。
      const teams = await teamsRepo.listForSubsidiary(subsidiaryId);
      // ready 時点の自社チームで写しも揃える (議論の担当判定が写しを読むため)。
      await refreshTeamOwnership();
      const recoveringDiscussions = new Set(teams.map(team => team.id));
      if (!gatewayClosed && !stopping) {
        teamDiscussionAnswers = discordDiscussionAnswers({ dbPort: deps.dbPort, guildId: guild.id, ownsTeam: teamOwnedByRuntime,
          getConfig: makeDiscordConfigRepo(deps.dbPort).get, run: deps.runHeadless, warn: message => log.warn(message) });
      }
      for (const team of teams) {
        await ensureTeamDiscordLayout({
          guild,
          db: deps.dbPort,
          teamId: team.id,
          name: team.name,
        }).catch((error) => log.warn(`team provision reconcile failed team=${team.id}: ${(error as Error).message}`));
        void readTeamDiscussionHistory(deps.dbPort, guild, team.id, () => gatewayClosed || stopping, Date.now(),
          channelId => hideoutRepo.isChannel(guild.id, channelId, null)).then(
          async messages => {
            recoveringDiscussions.delete(team.id);
            if (gatewayClosed || stopping) return;
            await teamDiscussionAnswers?.recover(team.id, messages);
          },
          () => log.warn(`team discussion history incomplete team=${team.id}`),
        ).catch(() => log.warn(`team discussion reply recovery failed team=${team.id}`));
      }
      if (!gatewayClosed && !stopping) {
        teamDiscussionFacilitation = startTeamDiscussionFacilitation({ guild, dbPort: deps.dbPort, subsidiaryId,
          historyReady: teamId => !recoveringDiscussions.has(teamId), ownsTeam: teamOwnedByRuntime,
          run: deps.runHeadless, supportsImageInput: deps.teamDiscussionImageInput, warn: message => log.warn(message) });
      }
      // 部署フォーラム (departments.md §9.3)。 自社所有・既定でない・稼働中の部署だけ。
      for (const department of await departmentsRepo.listForOrganization(subsidiaryId ?? null)) {
        await provisionDepartmentForum(guild, department)
          .catch((error) => log.warn(`department forum reconcile failed department=${department.id}: ${(error as Error).message}`));
      }
      // 子会社モード: 受付チャンネルを自動作成 (手動 channel_id 指定がある場合はそれを優先)。
      if (deps.subsidiary) {
        try {
          if (!subsidiaryIntakeChannelId) {
            subsidiaryIntakeChannelId = await ensureIntakeChannel(guild, configRepo, layout.metaCategoryId);
            log.info(`subsidiary intake channel ensured id=${subsidiaryIntakeChannelId} guild=${guild.id}`);
          }
        } catch (e) {
          log.warn(`subsidiary intake channel ensure failed guild=${guild.id}: ${(e as Error).message}`);
        }
      }
      // 本社内 desk: 「タスク依頼」チャンネルを本社 guild に自動作成する。
      // desk の窓口 (kd窓口など) はカテゴリを持たないチャンネル (2026-10-10 neco 指示)。
      if (deps.desk) {
        try {
          if (!deskChannelId) {
            deskChannelId = await ensureDeskChannel(guild, configRepo, deps.desk.id, deps.desk.channelName);
            await deps.desk.onChannelResolved?.(deskChannelId);
            log.info(`desk channel ensured id=${deskChannelId} name=${deps.desk.channelName} guild=${guild.id}`);
          } else {
            await detachFromCategory(guild, deskChannelId);
          }
        } catch (e) {
          log.warn(`desk channel ensure failed guild=${guild.id}: ${(e as Error).message}`);
        }
      }
      webhooks = new WebhookPool(guild, sessionChannelsRepo, {
        // webhook を用意する待ちが上限を超えたら、 理由を記録する (spec/feature/discord-relay-health.md CC-RLYH-07)。
        onPrepareTimeout: (info) => reportRelayDrop(relayDropRecorder, log, {
          sessionId: info.sessionId ?? null, reason: "webhook_timeout", path: "webhook-pool",
        }),
      });
      // egress ポートはプロセスに 1 本しかないので、本社 Bot だけが握る。子会社 Bot は
      // 同じ base deps を共有しているため、ここで絞らないと最後に ready した子会社 guild が
      // 本社の executor を上書きし、本社担当部署宛ての egress が全て弾かれる。
      // ドメインレビュー投稿口も egress と同じく本社 Bot だけが握る。
      // 子会社 guild に本社プロジェクトのドメイン情報を流さないため。
      if (!deps.subsidiary && deps.setDomainReviewPoster) {
        domainReviewPosterRegistered = true;
        deps.setDomainReviewPoster(createDiscordDomainReviewPoster({
          guild,
          sessionChannels: sessionChannelsRepo,
          resolveHoukokuChannelId: () => configRepo.all().houkoku_channel_id ?? null,
          resolveWorkspaceRoots: () => deps.resolveWorkspaceRoots?.() ?? [],
          log,
        }));
      }
      const setEgressExecutor = deps.setFederationEgressExecutor;
      if (!deps.subsidiary && setEgressExecutor) {
        federationEgressRegistered = true;
        setEgressExecutor(createFederationEgressExecutor({
          guildId: guild.id,
          fetchChannel: (channelId) => guild.channels.fetch(channelId),
          getWebhook: (channelId) => webhooks!.getForChannel(channelId),
          // 質問カードの embeds / components は Discord API の生 JSON で組む (連合の描画は SDK の builder を使わない)。
          send: (client, options) => webhooks!.send(client, options as WebhookMessageCreateOptions),
          react: async (channelId, messageId, emoji) => {
            const channel = await guild.channels.fetch(channelId);
            if (!channel || (channel.type !== ChannelType.GuildText && channel.type !== ChannelType.PublicThread)) return false;
            const message = await channel.messages.fetch(messageId);
            await message.react(emoji);
            return true;
          },
          log,
        }));
      }
      const setMirrorOpener = deps.setFederationMirrorPostOpener;
      if (!deps.subsidiary && setMirrorOpener) {
        federationMirrorRegistered = true;
        // 拠点で起動したセッションを Session フォーラムへ映す投稿 (SPEC-FED-SITE-SESSION-MIRROR)。
        // Bot が立てた投稿は forum 起動の対象外なので、本社では起動しない。
        setMirrorOpener(async ({ title, text }) => {
          const forumId = layout?.forumMode ? layout.sessionForumId : "";
          if (!forumId) throw new Error("Session forum is not configured");
          const forum = await guild.channels.fetch(forumId);
          if (!forum || forum.type !== ChannelType.GuildForum) throw new Error("Session forum not found");
          const post = await forum.threads.create({ name: title, message: { content: text, allowedMentions: { parse: [] } } });
          return { guildId: guild.id, channelId: post.id };
        });
      }
      if (env.applicationId) {
        try {
          if (deps.subsidiary) {
            // 子会社 guild は安全なセッション内操作だけ登録する。作業依頼 / spawn 系は
            // 引き続き受付チャンネルのメッセージ → ガードゲート経由に限定する。
            await registerGuildCommands(env.token!, env.applicationId, env.guildId!, {
              subsidiary: true,
              isWorkflowEnabled,
            });
            log.info(`slash commands registered (subsidiary allowed-only) guild=${env.guildId}`);
          } else {
            await registerGuildCommands(env.token!, env.applicationId, env.guildId!, {
              isWorkflowEnabled,
            });
            log.info(`slash commands registered guild=${env.guildId}`);
          }
          // 無効化 / 再有効化を検知して登録内容を張り替える (フラグだけ切り替わって
          // コマンドが残る状態を作らない)。リアクション購読は独立 watcher が扱う。
          commandRegistrationWatch = startCommandRegistrationWatch({
            signature: () => workflowCommandSignature(isWorkflowEnabled),
            reregister: async () => {
              await registerGuildCommands(env.token!, env.applicationId!, env.guildId!, {
                subsidiary: !!deps.subsidiary,
                isWorkflowEnabled,
              });
            },
            log,
          });
        } catch (e) {
          log.warn(`slash command registration failed guild=${env.guildId}: ${(e as Error).message}`);
        }
      } else {
        log.warn("CONCORDIA_DISCORD_APPLICATION_ID missing; slash commands are not registered");
      }
      scheduleBackground("delegation template cache prewarm", async () => {
        const templates = await prewarmDelegationTemplateCache(deps.concordiaUrl, log);
        log.info(`delegation template cache prewarmed templates=${templates.length}`);
      }, 100);
      void excubitorProjectCache
        .get(excubitorBaseUrl(), { info: (m) => log.info(m), warn: (m) => log.warn(m) })
        .catch((e) => log.warn(`excubitor project cache warmup failed: ${(e as Error).message}`));
      // コストチャンネルへの投稿・編集は撤去した。 残量・費用は Discord/Slack に投稿せず、 Concordia の WebUI で見る
      // (neco 決定 2026-12-06)。 チャンネル自体の管理 (layout) はそのまま。
      // concordia-monitor: アクティブなセッション数 + 最終更新時間を定期更新.
      const refreshMonitor = instrumentDiscord("monitorRefresh", async () => {
        await guild.channels.fetch();
        layout = await ensureDiscordLayout(guild, configRepo, await resolveLayoutOpts());
        const monitorCh = guild.channels.cache.get(layout.monitorChannelId);
        if (!monitorCh || monitorCh.type !== ChannelType.GuildText) {
          log.warn(`monitor channel unavailable id=${layout.monitorChannelId}`);
          return;
        }
        await upsertMonitorChannelMessage(
          monitorCh,
          await deps.readModel.getMonitorSnapshot({
            canShowSession: async (sessionId) => {
              const id = (await sessionChannelsRepo.findBySessionId(sessionId))?.channel_id;
              return !!id && canShareMonitorSource(guild.channels.cache.get(id), monitorCh);
            },
            subsidiaryId,
            channelForSession: async (sessionId) => (await sessionChannelsRepo.findBySessionId(sessionId))?.channel_id ?? null,
          }),
          (k) => configRepo.get(k),
          (k, v) => configRepo.set(k, v),
          {
            stats: getEgressDedupStats(),
            // 本社モニターのみ本社/子会社別コストを出す (子会社 Bot では出さない)。
          },
        );
      });
      const configuredMonitorMins = readOptionalIntEnv("CONCORDIA_DISCORD_MONITOR_REFRESH_MIN", 10, 1);
      const monitorMins = monitorRefreshMinutes(configuredMonitorMins);
      if (monitorMins > 0) {
        scheduleBackground("monitor channel boot refresh", refreshMonitor, 1000);
        monitorTimer = setInterval(() => {
          void refreshMonitor().catch((e) => log.warn(`monitor channel update failed: ${(e as Error).message}`));
        }, monitorMins * 60 * 1000);
        monitorTimer.unref?.();
      } else if (!deliverProgressStatusToDiscord()) {
        log.info(`monitor channel refresh withheld reason=${PROGRESS_STATUS_DROP_REASON}`);
      } else {
        log.info("monitor channel refresh disabled");
      }
      // 配達の停止判定 (spec/feature/discord-relay-health.md)。 本社のボットだけが、 本社のセッションを見て
      // 報告チャンネルへ知らせる。 読み取りと投稿だけで、 配達の再送や修復はしない。
      if (!subsidiaryId && !relayStallTimer) {
        const relayStallRepo = makeRelayStallRepo(deps.dbPort);
        const relayStallMonitor = createRelayStallMonitor({
          snapshot: async (nowSec) => await buildRelayHealthSnapshot({
            repo: relayStallRepo,
            drops: relayDropRecorder,
            nowSec,
            include: ownsSession,
          }),
          post: async (text) => {
            const channelId = layout?.metaChannels.houkoku;
            if (!channelId || !webhooks) return false;
            const client = await webhooks.getForChannel(channelId);
            if (!client) return false;
            const sent = await webhooks.send(client, { content: text, username: "Cc 配達監視", allowedMentions: { parse: [] } });
            return sent !== null;
          },
          log,
        });
        relayStallTimer = setInterval(() => {
          void relayStallMonitor.tick().catch((e) => log.warn(`relay-health: stall check failed: ${(e as Error).message}`));
        }, RELAY_STALL_TICK_MS);
        relayStallTimer.unref?.();
      }
      // pr-queue: 各セッションが作った PR のキューを定期更新 + pr.changed で即時再描画.
      const refreshPrQueue = instrumentDiscord("prQueueRefresh", async () => {
        await guild.channels.fetch();
        layout = await ensureDiscordLayout(guild, configRepo, await resolveLayoutOpts());
        const prQueueCh = guild.channels.cache.get(layout.prQueueChannelId);
        if (!prQueueCh || prQueueCh.type !== ChannelType.GuildText) {
          log.warn(`pr-queue channel unavailable id=${layout.prQueueChannelId}`);
          return;
        }
        await upsertPrQueueChannelMessage(
          prQueueCh,
          await deps.readModel.getPrQueueSnapshot({
            channelForSession: async (sessionId) => {
              const ch = await sessionChannelsRepo.findBySessionId(sessionId);
              if (!ch || ch.status === "ended") return null;
              return ch.channel_id;
            },
          }),
          (k) => configRepo.get(k),
          (k, v) => configRepo.set(k, v),
        );
      });
      // pr-queue を持たない構成 (子会社) では定期更新ごと skip する。
      const prMins = readOptionalIntEnv("CONCORDIA_DISCORD_PR_QUEUE_REFRESH_MIN", 0, 1);
      if (layout.prQueueChannelId && prMins > 0) {
        prQueueRefresh = () => { void refreshPrQueue(); };
        scheduleBackground("pr-queue channel boot refresh", refreshPrQueue, 1000);
        prQueueTimer = setInterval(() => {
          void refreshPrQueue().catch((e) => log.warn(`pr-queue channel update failed: ${(e as Error).message}`));
        }, prMins * 60 * 1000);
        prQueueTimer.unref?.();
      } else if (layout.prQueueChannelId) {
        log.info("pr-queue channel refresh disabled");
      }
      // チーム管理: チーム一覧 + 一時停止/再開パネル (1 メッセージ更新型)。
      // 定期 tick は持たず、 boot と team.created / team.changed でだけ再描画する。
      const refreshTeamAdminPanel = instrumentDiscord("teamAdminPanelRefresh", async () => {
        const channelId = layout?.teamAdminChannelId;
        if (!channelId) return;
        const ch = guild.channels.cache.get(channelId);
        if (!ch || ch.type !== ChannelType.GuildText) {
          log.warn(`team-admin channel unavailable id=${channelId}`);
          return;
        }
        await upsertTeamAdminPanelMessage(
          ch,
          buildTeamAdminPanel(await teamsRepo.listForSubsidiary(subsidiaryId)),
          (k) => configRepo.get(k),
          (k, v) => configRepo.set(k, v),
        );
      });
      if (layout.teamAdminChannelId) {
        teamAdminRefresh = () => {
          // boot と連続イベントが重なっても、保存前の message id を同時に読んで
          // パネルを複数投稿しないよう更新を直列化する。
          teamAdminRefreshQueue = teamAdminRefreshQueue
            .then(refreshTeamAdminPanel)
            .catch((e) => log.warn(`team-admin panel update failed: ${(e as Error).message}`));
        };
        scheduleBackground("team-admin panel boot refresh", () => teamAdminRefresh?.(), 1500);
      }
      // 本社ランタイムでは Vestigium 監視だけを起動する。error.reported はログ・WebSocket・
      // 自動修正へ流すが、Discord errors チャンネルには転記しない。
      // errors を持たない構成 (子会社) では監視を立てない。
      if (layout.errorChannelId) {
        errorMonitor = startVestigiumErrorWatch();
      }
      // 状態カードは 3 タイミングのみ更新: spawn=作成 / 10分毎=更新 / Session-End=削除。
      // 10分毎: アクティブな session のカードは更新 (作成はしない)、 非アクティブは削除。
      const lay = layout;
      const statusSyncConcurrency = readPositiveIntEnv("CONCORDIA_DISCORD_STATUS_SYNC_CONCURRENCY", 2);
      const bootSyncDelayMs = readOptionalIntEnv("CONCORDIA_DISCORD_BOOT_SYNC_DELAY_MS", 0, 1000);
      const reconcileTaskWorkflowOrphans = createTaskWorkflowOrphanReconciler({
        guild, forumId: lay.forumMode ? lay.taskWorkflowForumId : "", bindings: sessionChannelsRepo,
        findSession: async (id) => await deps.sessionsRepo.findSession(id),
        findRun: (id) => delegationRepo.findRun(id),
        log, dryRun: () => process.env.CONCORDIA_DISCORD_ORPHAN_RECONCILE_DRY_RUN === "1",
      });
      const runSessionForumReconcile = instrumentDiscord("sessionForumReconcile", async (reason: string): Promise<void> => {
        // 所要時間を残す。 行ごとの状態読みが1回1.9秒の停止を起こしていたのを、ログの時刻
        // 突き合わせでしか見つけられなかった (FS-16)。
        const startedAt = Date.now();
        // sessions の状態は各照合の頭で 1 回だけ JOIN して読む (行ごとに metadata を読まない)。
        const lostChannels = await reconcileLostSessionChannels({
          guild, layout: lay, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined,
        });
        const ended = await reconcileEndedSessionChannels({
          guild, layout: lay, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined,
        });
        const orphaned = await reconcileOrphanedSessionChannels({
          guild, layout: lay, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined,
          dryRun: process.env.CONCORDIA_DISCORD_ORPHAN_RECONCILE_DRY_RUN === "1",
        });
        await reconcileTaskWorkflowOrphans();
        const active = await reconcileActiveSessionForumThreads({
          guild, layout: lay, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined,
          listActiveSessionIds: async () => {
            const owned: string[] = [];
            for (const session of await deps.sessionsRepo.listSessions({ status: "active" })) {
              if (await ownsSession(session.id)) owned.push(session.id);
            }
            return owned;
          },
          restoreMissing: async (sessionId) => {
            const state = await deps.readModel.getSessionRelayState(sessionId);
            if (!state || state.status !== "active") return;
            // 相談のチャンネルを失ったプライベート相談を Session フォーラムへ作り直さない (内容が共有面に出る)。
            if (await privateConsultationsRepo.findBySession(sessionId)) return;
            const surface = resolveForumSessionSurface(lay, state.delegationRunId);
            const teamId = (await deps.sessionsRepo.findSession(sessionId))?.team_id ?? null;
            const runtimeTeamId = await teamOwnership.ownsNow(teamId) ? teamId : null;
            const surfaceLayout = {
              ...lay,
              sessionForumId: await resolveTeamSessionForumId(
                teamsRepo,
                runtimeTeamId,
                surface.label === "TaskWorkflow" ? "task" : "session",
                surface.label === "TaskWorkflow" ? surface.forumId : await sessionDepartmentForumId(sessionId, surface.forumId),
              ),
            };
            await onSessionRegistered({
              guild, layout: surfaceLayout, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined, readWorkPhase,
            }, {
              sessionId,
              agentType: state.provider,
              delegationEmoji: state.delegationEmoji,
              roleLabel: state.roleLabel,
              repoPath: state.repoPath,
              branch: state.branch,
              model: state.model,
              effortLevel: state.effortLevel,
              fastMode: state.fastMode,
              currentTask: state.currentTask,
              projectCodes: projectResolver.codesForRepos(readActiveRepos(state)),
              surfaceLabel: state.delegationRunId ? "TaskWorkflow" : "Session",
              delegationRunId: state.delegationRunId,
              webhookName: state.webhookName,
              webhookAvatarUrl: state.webhookAvatarUrl,
            });
          },
        });
        log.info(
          `session-forum ${reason} reconcile: scanned=${Math.max(lostChannels.scanned, ended.scanned)}`
          + ` active=${active.reconciled} lost=${lostChannels.reconciled} ended=${ended.reconciled}`
          + ` lostDrift=${lostChannels.drifted} endedDrift=${ended.drifted}`
          + ` orphaned=${orphaned.reconciled}/${orphaned.scanned}`
          + ` changed=${active.reconciled + lostChannels.reconciled + ended.reconciled + orphaned.reconciled}`
          + ` durationMs=${Date.now() - startedAt}`,
        );
      });
      const runTestForumReconcile = instrumentDiscord("testForumReconcile", async (reason: string): Promise<void> => {
        // 定期ジョブの所要時間を必ず残す。 これが無かったため、 イベントループ停止の
        // 犯人がこの reconcile だと突き止めるのに毎回ログの時刻突き合わせが要った
        // ([[2026-09-03-test-forum-reconcile-event-loop-stall]])。
        const startedAt = Date.now();
        if (!lay.forumMode || !lay.testForumId) {
          log.info(`test-forum ${reason} reconcile skipped; forum mode disabled`);
          return;
        }
        if (!deps.revisorTestWorkflow) {
          log.warn(`test-forum ${reason} reconcile skipped; Revisor Test Workflow source unavailable`);
          return;
        }
        const source = deps.revisorTestWorkflow;
        // 子会社は関係 project の PR だけを載せる (本社の全 PR を出張先へ漏らさない)。
        // 本社 (deps.subsidiary 無し) は従来どおり全件。 spec §3.4。
        const projectScope = deps.subsidiary ? deps.subsidiary.resolveProjects() : null;
        const inScope = <T extends { repoOrigin: string }>(rows: readonly T[]): T[] =>
          projectScope ? filterByProjectScope(rows, projectScope) : [...rows];
        // 掲載対象は Test OK 限定ではなく open な local PR 全件 (登録・審査時点で載せる)。
        const openPullRequests = inScope(
          (await source.listOpenLocalPrs()).map((pr) => ({ ...pr, repoOrigin: pr.repository })),
        );
        // 終局状態は archive 前の「マージしました」通知にだけ使う。取得不能でも従来どおり
        // 候補外の投稿と関連セッションを閉じ、原因はログへ残す。
        const terminalPullRequests = source.listTerminalLocalPrs
          ? await source.listTerminalLocalPrs().catch(() => {
            // Upstream の error body は credentials / private endpoint / local path を
            // 含み得るため、同期を継続する事実だけを記録する。
            log.warn(`test-forum ${reason} terminal PR lookup failed; continuing without terminal status`);
            return [];
          })
          : [];
        // 新規掲載時に提出セッションの操作者へメンションする。 解決失敗は掲載を止めない。
        //
        // 解決は **新規掲載する候補の直前だけ** に絞る。 候補全件を先に引くと、 掲載済み
        // ばかりで新規 0 件の周期でも `session_events` を候補数ぶん同期走査してしまい、
        // それが reconcile の所要時間のほぼ全部だった
        // ([[2026-09-03-test-forum-reconcile-event-loop-stall]] Phase 2)。
        const resolveMentions = async (sessionId: string): Promise<readonly string[]> =>
          (await resolveSessionMentions(
            async (id, limit) => await deps.sessionsRepo.recentEvents(id, limit),
            [sessionId],
          )).get(sessionId) ?? [];
        const scopedTerminalPullRequests = inScope(terminalPullRequests.map((pullRequest) => ({
          pullRequestId: pullRequest.pullRequestId,
          reviewReportVersion: pullRequest.reviewReportVersion,
          repoOrigin: pullRequest.repository,
          prNumber: pullRequest.number,
          status: pullRequest.status,
          mergeCommitSha: pullRequest.mergeCommitSha,
        })));
        const result = await reconcileTestForum({
          candidates: buildTestForumCandidates(openPullRequests),
          resolveMentions,
          terminalPullRequests: scopedTerminalPullRequests,
          surfaces: testSurfacesRepo,
          // 子会社は関連プロジェクトから外した PR の投稿を閉じる (本社は全件が範囲なので渡さない)。
          ...(projectScope ? { isInScope: (repoOrigin: string) => filterByProjectScope([{ repoOrigin }], projectScope).length > 0 } : {}),
          getTerminalDetail: (id) => source.getProductDetail(id),
          adapter: createTestForumDiscordAdapter(guild, lay.testForumId, reviewReportReceiptsRepo),
          qa: testForumQa,
          log,
        });
        log.info(
          `test-forum ${reason} reconcile: scanned=${result.scanned} kept=${result.kept}`
          + ` updated=${result.updated} created=${result.created} closed=${result.closed}`
          + ` failed=${result.failed} open=${openPullRequests.length} terminal=${scopedTerminalPullRequests.length}`
          + ` changed=${result.updated + result.created + result.closed} durationMs=${Date.now() - startedAt}`
          // project names are operator-controlled configuration. Keep them out of logs to avoid
          // leaking subsidiary relationships or allowing control characters to forge log lines.
          + (projectScope ? ` projectScopeCount=${projectScope.length}` : ""),
        );
      });
      testForumRefresh = createTestForumRefreshTrigger({
        reconcile: runTestForumReconcile,
        warn: log.warn,
      });
      const runStatusReconcile = instrumentDiscord("statusReconcile", async (reason: string): Promise<void> => {
        if (reconcileRunning) {
          log.info(`status-card ${reason} reconcile skipped; previous run still active`);
          return;
        }
        reconcileRunning = true;
        try {
          const lost = await reconcileLostStatusCards({ guild, configRepo, readModel: deps.readModel, log });
          log.info(`status-card ${reason} reconcile: scanned=${lost.scanned} removed=${lost.removed}`);
          const activeRows = await sessionChannelsRepo.listActive();
          await runWithConcurrency(activeRows, statusSyncConcurrency, async (row) => {
            await upsertStatusCardForSession({
              guild, layout: lay, configRepo, sessionChannelsRepo,
              readModel: deps.readModel, log,
            }, row.session_id, { allowCreate: true });
          });
          const pruned = await pruneStatusCategoryChannels({ guild, layout: lay, repo: sessionChannelsRepo, configRepo, log });
          if (pruned.deleted > 0) {
            log.info(`status-category ${reason} sweep: scanned=${pruned.scanned} deleted=${pruned.deleted}`);
          }
        } finally {
          reconcileRunning = false;
        }
      });
      scheduleBootForumReconciliations({
        delayMs: bootSyncDelayMs,
        schedule: scheduleBackground,
        reconcileSessionForum: () => runSessionForumReconcile("boot"),
        reconcileTestForum: () => testForumRefresh!("boot"),
        log,
      });
      // 既定 300 秒。 30 秒だと Discord client (本社 + 子会社) の本数ぶん同時に走り、
      // 30 秒ごとにイベントループを数秒止めていた。 掲載の即時性は pr.changed の
      // イベント契機が担うので、 定期実行は取りこぼしを拾う整合スイープに徹する
      // ([[2026-09-03-test-forum-reconcile-event-loop-stall]])。
      const testForumReconcileSec = readOptionalIntEnv(
        "CONCORDIA_DISCORD_TEST_FORUM_RECONCILE_SEC",
        300,
        5,
      );
      if (testForumReconcileSec > 0) {
        testForumTimer = setInterval(() => {
          void testForumRefresh?.("periodic");
        }, testForumReconcileSec * 1000);
        testForumTimer.unref?.();
      } else {
        log.info("test-forum periodic reconcile disabled");
      }
      // 相談の後始末の見回り (24 時間の期限・共有の締め切り・削除の再試行、 tech-consultation.md §7)。
      // 毎朝 1 回 (既定 9 時、 CONCORDIA_CONSULT_CLOSURE_HOUR)。 1 時間ごとに時刻を見て、 その日まだなら回す。
      const consultClosureHour = Math.min(23, readOptionalIntEnv("CONCORDIA_CONSULT_CLOSURE_HOUR", 9, 0));
      let consultClosureLastDay: string | null = null;
      consultClosureTimer = setInterval(() => {
        const day = dailySweepDay(Date.now(), consultClosureHour, consultClosureLastDay);
        if (!day) return;
        consultClosureLastDay = day;
        void consultationClosure.sweep()
          .catch((e) => log.warn(`consultation closure sweep failed: ${(e as Error).message}`));
      }, 60 * 60 * 1000);
      consultClosureTimer.unref?.();
      // 個人の AI 予算の付与・調整の DM 通知は撤去した。 予算は Concordia の WebUI で見る (neco 決定 2026-12-06)。
      if (bootSyncDelayMs > 0) {
        scheduleBackground("status-card boot reconcile", () => runStatusReconcile("boot"), bootSyncDelayMs);
      } else {
        log.info("status-card boot reconcile disabled");
      }
      const reconcileSec = readOptionalIntEnv("CONCORDIA_DISCORD_STATUS_RECONCILE_SEC", 0, 60);
      if (reconcileSec > 0) {
        reconcileTimer = setInterval(() => {
          void runStatusReconcile("periodic")
            .catch((e) => log.warn(`status-card periodic reconcile failed: ${(e as Error).message}`));
          void runSessionForumReconcile("periodic")
            .catch((e) => log.warn(`session-forum periodic reconcile failed: ${(e as Error).message}`));
        }, reconcileSec * 1000);
        reconcileTimer.unref?.();
      } else {
        log.info("status-card periodic reconcile disabled");
      }
      // 終了したセッションのチャンネル/スレッドを閉じる照合は、状態カードの定期照合を OFF にしていても回す。
      // OFF のままだと起動時の 1 回だけになり、終了イベントを取りこぼしたものが次の再起動まで開いたまま
      // 残っていた (2026-11-17)。0 で止める。
      const forumReconcileSec = readOptionalIntEnv("CONCORDIA_DISCORD_SESSION_FORUM_RECONCILE_SEC", 600, 60);
      if (reconcileSec <= 0 && forumReconcileSec > 0) {
        forumReconcileTimer = setInterval(() => {
          void runSessionForumReconcile("periodic")
            .catch((e) => log.warn(`session-forum periodic reconcile failed: ${(e as Error).message}`));
        }, forumReconcileSec * 1000);
        forumReconcileTimer.unref?.();
      }
      // カテゴリ 50 チャンネル上限対策: 最終更新が 48h より前のチャンネルを
      // ログ保存してから削除する (sessions/archive カテゴリ、 稼働中は保護)。
      // 起動時に 1 回 + 以降 1 時間ごと。
      const runStaleSweep = instrumentDiscord("staleChannelSweep", async (): Promise<void> => {
        const r = await archiveStaleChannels({ guild, layout: layout!, repo: sessionChannelsRepo, log });
        log.info(`stale-channel sweep: scanned=${r.scanned} archived=${r.archived}`);
      });
      const staleBootDelayMs = readOptionalIntEnv("CONCORDIA_DISCORD_STALE_BOOT_SWEEP_DELAY_MS", 0, 1000);
      if (staleBootDelayMs > 0) {
        scheduleBackground("stale-channel boot sweep", runStaleSweep, staleBootDelayMs);
      } else {
        log.info("stale-channel boot sweep disabled");
      }
      const staleSweepSec = readOptionalIntEnv("CONCORDIA_DISCORD_STALE_SWEEP_SEC", 0, 60 * 60);
      if (staleSweepSec > 0) {
        staleChannelTimer = setInterval(() => {
          void runStaleSweep().catch((e) => log.warn(`stale-channel sweep failed: ${(e as Error).message}`));
        }, staleSweepSec * 1000);
        staleChannelTimer.unref?.();
      } else {
        log.info("stale-channel periodic sweep disabled");
      }
      // Forum の状態タグで作業中を表し、 summary / final_answer が実際に投稿されるまで保持する。
      // 「🔄 作業中…」の本文は出さない (discord-progress-status-silence.md)。タグとチャンネル名は残す。
      workingPost = new WorkingPost({
        log: (m) => log.warn(`working-post: ${m}`),
        enabled: async (sessionId) => deliverProgressStatusToDiscord() && await sessionOutputEnabled(sessionId, "working_post"),
        post: async (sessionId) => {
          const client = webhooks ? await webhooks.getForSession(sessionId) : null;
          if (!client || !webhooks) return null;
          return (await webhooks.send(client, { content: WORKING_POST_TEXT, username: "Concordia" }))?.id ?? null;
        },
        remove: async (sessionId, messageId) => { await webhooks?.deleteForSession(sessionId, messageId); },
      });
      const sessionWorkingPost = workingPost;
      channelWorkState = new ChannelWorkState({
        log: (m) => log.info(`channel-work-state: ${m}`),
        setWorking: async (sessionId, working) => {
          await sessionWorkStateApply(
            { guild, layout: layout!, repo: sessionChannelsRepo, log },
            { sessionId, working },
          );
          await sessionWorkingPost.setWorking(sessionId, working);
        },
      });
      unsubscribe = eventBus.subscribe((ev) => routeEvent(ev, guild));
      phaseTitleSync?.stop();
      phaseTitleSync = startForumPhaseTitleSync({
        guild, channels: sessionChannelsRepo, sessions: deps.sessionsRepo, log,
        // 相談のスレッドは作業段階の絵文字でも改名しない (2026-10-06 neco 指示)。
        ownsSession: async (sessionId) => await ownsSession(sessionId) && !await isConsultationSession(sessionId),
      });
      deps.onRuntimeState?.({ running: true, status: "ready" });
    } catch (e) {
      const message = (e as Error).message;
      log.error(`ready handler failed: ${message}`);
      stopAfterGatewayInstability("ready_handler_failed", message);
    }
  });
  const onClientReady = (readyClient: Client<true>): void => {
    readyInitialization ??= initializeReady(readyClient);
  };
  client.on(Events.ClientReady, onClientReady);
  clientListenerCleanup.push(() => client.off(Events.ClientReady, onClientReady));

  const receiveTeamDiscussionPost = (message: Message, live = false) => {
    if (!message.guildId || message.author.bot || message.webhookId || message.system) return;
    void (async () => {
      if (!await collectTeamMessage(deps.dbPort, teamOwnedByRuntime, message)) return;
      if (live) await teamDiscussionAnswers?.receive(message)
        .catch(() => log.warn(`team discussion Notion reply admission failed for message ${message.id}`));
    })().catch(() => log.warn(`team discussion message store failed for message ${message.id}`));
  };
  const forwardProjectWorkPost = (message: Message) => {
    if (gatewayClosed || stopping || chatRelaySurface?.handlesMessage(message)) return;
    void receiveProjectWorkPost(message, userId =>
      gatewayClosed || stopping ? null : staffRepo.roleOf("discord", userId))
      .catch((error: unknown) => log.warn(
        `project work post failed for message ${message.id}: ${error instanceof Error ? error.name : "unknown"}`));
  };
  const articles = await discordArticleFlow(deps.dbPort,client,env.guildId,{
    subsidiary: Boolean(deps.subsidiary),
    isIntakeUserAllowed: deps.isKnowledgeIntakeUserAllowed,
    log: message => log.info(message),
  });
  // 📚 はナレッジフローの起動 (KF-9)。 workflow.reaction に依らず購読し、子会社 Bot は購読しない。
  if (!deps.subsidiary) {
    const onKnowledgeReaction = instrumentDiscord("reactionAddEvent", (reaction: MessageReaction | PartialMessageReaction, user: User | PartialUser) => {
      if (gatewayClosed || stopping || !inScope(reaction.message.guildId)) return;
      void articles.react(reaction, user).catch(error => log.warn("Discord article reaction failed: "+String(error)));
    });
    client.on(Events.MessageReactionAdd, onKnowledgeReaction);
    clientListenerCleanup.push(() => client.off(Events.MessageReactionAdd, onKnowledgeReaction));
  }
  const onMessageCreate = instrumentDiscord("messageCreate", (msg) => {
    if (gatewayClosed || stopping) return;
    // 自分の guild 以外 (共有 Client 上の本社/他子会社イベント) は無視。
    if (!inScope(msg.guildId)) return;
    if (isHideoutChannel(hideoutRepo, msg.guildId, msg.channel)) return;
    if (/^ナレッジ監視\s+(登録|解除)(?:\s|$)/.test(msg.content ?? "")) {
      void articles.command(msg).catch(error => log.warn("Article channel command failed: "+String(error)));
      return;
    }
    // ナレッジフローの監視チャンネル (と公開スレッド) の投稿はナレッジフローが受け持つ。
    // Cc の通常の受付 (業務投稿・セッション振り分け・チャット) へは回さない (spec/feature/slack-knowledge-flow.md KF-6)。
    if (articles.monitored(msg)) {
      void articles.receive(msg).catch(error => log.warn("Discord article receipt failed: "+String(error)));
      return;
    }
    companyPinSharing.pinNotice(msg);
    forwardProjectWorkPost(msg);
    receiveTeamDiscussionPost(msg, true);
    // サービスへ中継する指定チャンネル (spec/feature/discord-chat-relay.md)。 受け持った発言は他の ingress へ回さない。
    if (chatRelaySurface?.handlesMessage(msg)) {
      void chatRelaySurface.message(msg).catch((error) => log.warn(`discord chat relay failed: ${(error as Error).name}`));
      return;
    }
    if (cloudObservationForum?.handles(msg)) {
      void cloudObservationForum.answer(msg).catch(() => log.warn("cloud observation answer rejected or delivery incomplete"));
      return;
    }
    // 管制チャンネルの投稿は状況確認と一括指示の入口。 他の ingress へ回さない。
    if (controlChannelDiscord?.handlesMessage(msg)) {
      void controlChannelDiscord.message(msg).catch((error) => log.warn(`control channel post failed: ${String(error)}`));
      return;
    }
    // デイリーゴールチャンネル (とその聞き返しスレッド) の投稿は登録の入口。 他の ingress へ回さない。
    if (dailyGoalDiscord?.handlesMessage(msg)) {
      void dailyGoalDiscord.message(msg).catch((error) => log.warn(`daily goal post failed: ${String(error)}`));
      return;
    }
    if (sprintDialoguesDiscord?.handlesMessage(msg)) {
      void sprintDialoguesDiscord.message(msg).catch(error => log.warn(`sprint dialogue input failed: ${String(error)}`));
      return;
    }
    if (deskDiscord?.handlesMessage(msg)) {
      void deskDiscord.message(msg).catch((error) => log.warn(`request desk message failed: ${String(error)}`));
      return;
    }
    if (choresDiscord?.handlesMessage(msg)) {
      void choresDiscord.message(msg).catch((error) => log.warn(`chores message failed: ${String(error)}`));
      return;
    }
    void (async () => {
      // Test Forum スレッドへの人間の投稿はテストセッションの起動/指示。
      // 通常の ingress (セッションチャンネル/受付) より先に判定し、 対象なら委ねない。
      if (layout?.testForumId) {
        const handled = await handleTestForumMessage(msg, {
          testForumId: layout.testForumId,
          surfaces: testSurfacesRepo,
          concordiaUrl: deps.concordiaUrl,
          workspaceRoots,
          isLaunchUserAllowed: deps.isLaunchUserAllowed,
          isSessionAlive: async (sessionId) => (await deps.sessionsRepo.findSession(sessionId))?.status === "active",
          // emitSessionInject が未配線でも投稿を黙って捨てない (📨 を返しておいて
          // 実際には届かない、 を避ける)。 リアクションワークフローと同じ経路へ落とす。
          injectToSession: (sessionId, text, source) => {
            if (deps.emitSessionInject) {
              deps.emitSessionInject(sessionId, text, source);
              return;
            }
            eventBus.emit({
              type: "session.inject",
              target_session_id: sessionId,
              text,
              source,
              ts: Math.floor(Date.now() / 1000),
            });
          },
          log,
        }).catch((e) => {
          log.warn(`test-forum message handler failed channel=${msg.channelId}: ${(e as Error).message}`);
          return false;
        });
        if (handled) return;
      }
      await measuredHandleIngressMessage({
        configRepo,
        sessionChannelsRepo,
        sessionsRepo: deps.sessionsRepo,
        concordiaUrl: deps.concordiaUrl,
        routeFederationIngress: deps.routeFederationIngress,
        federationRoutesIngress: deps.federationRoutesIngress,
        isFederationSiteOwner: deps.isFederationSiteOwner,
        // 発言者の判定と保留 (持ち主は渡す・許可した相手は別アカウントのセッションだけ・他は保留)。
        inputAuthority: deps.inputAuthority,
        heldInputs,
        log,
        // 単発絵文字 (🙏 / 🫡 等) をリアクションワークフローに流すための解決系。
        chatRepo: deps.chatRepo,
        onHumanReturn: deps.onHumanReturn,
        messageMap,
        // 巡回の投稿先チャンネル (子会社 guild 等) の会話を取り込む (spec/feature/patrol-chat.md §個別チャンネル)。
        patrolChannelFor: deps.patrolChannelFor,
        workflow: reactionWorkflow,
        isWorkflowUserAllowed: deps.isReactionWorkflowUserAllowed,
        isSessionEndUserAllowed: deps.isSessionEndUserAllowed,
        // 相談の部署のセッションでは一言の「終了」も終了の指示 (tech-consultation.md §6.1)。
        isConsultSession: isProjectlessConsultSession,
        // 相談部屋の添付は相談者ごとの置き場所へ (相談セッションが開けるのはその中だけ。 consult-attachments.ts)。
        consultAttachmentDir: async (sessionId) => await isProjectlessConsultSession(sessionId)
          ? consultAttachmentDir(tmpdir(), requesterFromSessionMetadata((await deps.sessionsRepo.findSession(sessionId))?.metadata))
          : null,
        conversationIngress,
        isPlanDecisionUserAllowed: isSessionControlUserAllowed,
        resolveReactionMappings: deps.resolveReactionMappings,
        // 窓口: 子会社 Bot なら受付チャンネル、 本社 Bot なら desk のタスク依頼チャンネル。
        // どちらも同じガードゲートに通す (ingress は種別を知らない)。 両方は同時に持たない
        // (子会社 Bot に desk は配線されない)。
        intake: resolveIntake(deps, subsidiaryIntakeChannelId, deskChannelId),
        subsidiary: Boolean(deps.subsidiary),
        // Session forum の聞き返しへの返信を回答として取り込み、 spawn を再開する。
        handleForumSpawnIntakeReply: (input) => handleForumSpawnIntakeReply(
          {
            store: forumSpawnIntakes,
            isLaunchUserAllowed: deps.isLaunchUserAllowed,
            resumeSpawn: resumeForumSpawnIntake,
            reply: replyToForumThread,
            log,
          },
          input,
        ),
        // ドメインレビュー投稿への返信 → Cc の回答台帳 + plan の突合資料。
        // 判定と書き戻しは backend 側に置く (chat が worker の構成でも同じ経路)。
        handleDomainReviewReply: async (input) => {
          const result = await callConcordia<{
            handled: boolean;
            authorized?: boolean;
            kind?: string;
            plan_appended?: boolean;
            note_delivery?: NoteDeliveryView;
          }>(
            deps.concordiaUrl,
            "POST",
            "/v1/domain-review/replies",
            {
              platform: "discord",
              message_id: input.messageId,
              author_id: input.authorId,
              text: input.text,
              source: input.source,
            },
          );
          if ("error" in result || !result.handled) return { handled: false };
          if (result.authorized === false) {
            return {
              handled: true,
              reply: OWNER_ONLY_REPLY,
            };
          }
          if (result.kind === "plan-question") {
            return {
              handled: true,
              reply: result.plan_appended
                ? "回答を plan の突合資料に追記しました。"
                : "回答を記録しました (plan ファイルへの追記はできませんでした)。",
            };
          }
          // domain-note: Anatomia の review-notes への受け渡し結果。ドメインが決まらなければ
          // 返信先に選択ダイアログを出す (spec domain-review-discord §4.2)。
          return result.note_delivery
            ? {
              handled: true,
              reply: domainReviewNoteReplyText(result.note_delivery),
              components: buildDomainReviewNoteComponents(result.note_delivery),
            }
            : { handled: true, reply: "ドメインへの指摘を記録しました。" };
        },
        handlePlanReply: async (sessionId, text, authorId) => {
          const match = text.match(/^\s*\[([ABC])\](?:\s+([\s\S]+))?\s*$/i);
          if (!match) return { handled: false };
          const directorCase = await ingressDirectorRepo.findLatestCaseForSession(sessionId);
          if (!directorCase) return { handled: false };
          const plan = (await ingressDirectorRepo.listDecisions(directorCase.id))
            .filter((decision) => decision.plan_version != null)
            .at(-1);
          if (!plan?.plan_version) return { handled: false };
          if (isSessionControlUserAllowed?.(authorId) !== true) {
            return {
              handled: true,
              reply: OWNER_ONLY_REPLY,
            };
          }
          const code = match[1]!.toUpperCase();
          const action = code === "A" ? "approve" : code === "B" ? "revise" : "discard";
          const instruction = match[2]?.trim();
          if (action === "revise" && !instruction) return { handled: true, reply: "Use `[B] <required changes>` to revise this plan." };
          const response = await fetch(`${deps.concordiaUrl}/v1/director/cases/${directorCase.id}/plan/action`, {
            method: "POST",
            headers: { "content-type": "application/json" },
            body: JSON.stringify({ action, version: plan.plan_version, ...(instruction ? { instruction } : {}) }),
          });
          if (!response.ok) return { handled: true, reply: `Plan action failed (${response.status}).` };
          return { handled: true, reply: action === "approve" ? "Plan approved." : action === "revise" ? "Revision requested; the previous card is superseded." : "Plan discarded." };
        },
      }, msg);
    })().catch((e) => {
      log.warn(`ingress handler failed channel=${msg.channelId}: ${(e as Error).message}`);
    });
  });
  client.on(Events.MessageCreate, onMessageCreate);
  clientListenerCleanup.push(() => client.off(Events.MessageCreate, onMessageCreate));

  // 各受付が所有する編集だけを渡す。デイリーゴールは元投稿の下書きを読み直す。
  const onMessageUpdate = instrumentDiscord("messageUpdate", (old: Message | PartialMessage, updated: Message | PartialMessage) => {
    if (gatewayClosed || stopping || !inScope(updated.guildId)) return;
    if (isHideoutChannel(hideoutRepo, updated.guildId, updated.channel)) return;
    const surface = dailyGoalDiscord;
    void (async () => {
      const channel = updated.channel;
      if (articles.monitored(updated)) {
        const edited = updated.partial ? await updated.fetch() : updated;
        if (edited.editedTimestamp && !/^ナレッジ監視\s/.test(edited.content)) await articles.receive(edited,old);
        return;
      }
      const parent = channel.isThread() ? channel.parent : channel;
      const owner = parent && "parentId" in parent ? await discussionOwner(deps.dbPort, parent.id, parent.parentId) : null;
      const routed = owner !== null && teamOwnedByRuntime(owner) && channel.type !== ChannelType.PrivateThread;
      let workChannel = false;
      try {
        workChannel = channel.type !== ChannelType.PrivateThread
          && await isWorkPostChannel(updated.guildId, updated.channelId);
      } catch (error: unknown) {
        log.warn(`project work channel lookup failed for message ${updated.id}: ${error instanceof Error ? error.name : "unknown"}`);
      }
      if (!routed && !surface && !workChannel) return;
      const message = updated.partial ? await updated.fetch() : updated;
      if (workChannel) forwardProjectWorkPost(message);
      if (routed) receiveTeamDiscussionPost(message);
      if (surface?.handlesMessage(message)) await surface.messageUpdated(message);
    })().catch((error) => log.warn(`daily goal edited post failed: ${String(error)}`));
  });
  client.on(Events.MessageUpdate, onMessageUpdate);
  clientListenerCleanup.push(() => client.off(Events.MessageUpdate, onMessageUpdate));

  // Discord で消された発言は、中央に保存した本文も消す (spec/data/log-retention.md §4)。
  const personalData = new PersonalDataRepo(deps.dbPort);
  clientListenerCleanup.push(attachMessageDeleteFollow(client, {
    inScope,
    isStopped: () => gatewayClosed || stopping,
    redact: (input) => personalData.redactDiscordMessages(input),
    log,
  }));

  const toForumSpawnThread = (thread: AnyThreadChannel): ForumSpawnThread => {
    const parent = thread.parent?.type === ChannelType.GuildForum ? thread.parent : null;
    return {
      id: thread.id,
      guildId: thread.guildId,
      parentId: thread.parentId,
      ownerId: thread.ownerId,
      name: thread.name,
      appliedTags: thread.appliedTags,
      availableTags: parent?.availableTags ?? [],
      fetchStarterMessage: async () => {
        const starter = await thread.fetchStarterMessage();
        return starter ? { content: starter.content } : null;
      },
      rename: async (name) => {
        await thread.setName(name);
      },
      fetchTagState: async () => {
        const freshThread = await thread.fetch(true);
        const freshParent = freshThread.parent?.type === ChannelType.GuildForum
          ? await freshThread.parent.fetch(true)
          : null;
        return {
          appliedTags: freshThread.appliedTags,
          availableTags: freshParent?.type === ChannelType.GuildForum ? freshParent.availableTags : [],
        };
      },
    };
  };
  // ThreadCreate と不足情報の回答からの spawn 続行が共有する deps。
  // forumId 無指定は Session フォーラム。 部署フォーラム (departments.md §9.3) なら、 自社所有で
  // 既定でない部署のフォーラムだけを受け付け、 その部署の文脈とフォーラムの webhook を使う。
  const forumSpawnDepsNow = async (forumId?: string | null): Promise<ForumSpawnDeps | null> => {
    const forumLayout = layout;
    const forumWebhooks = webhooks;
    if (!forumLayout?.forumMode || !forumWebhooks) return null;
    const isDepartmentForum = Boolean(forumId) && forumId !== forumLayout.sessionForumId;
    const department = isDepartmentForum ? await departmentForumContext(forumId!) : null;
    if (isDepartmentForum && !department) return null;
    const targetForumId = department ? forumId! : forumLayout.sessionForumId;
    return {
      sessionForumId: targetForumId,
      ...(department ? { department } : {}),
      // 事前ヒアリングの既定値は依頼者メモ (部署の会社 = この Bot の会社) から引く。
      consultIntakeDefaults: async (userId) => {
        const profile = await requesterProfilesRepo.find({
          subsidiary_id: subsidiaryId ?? null, platform: "discord", platform_user_id: userId,
        });
        return profile ? { skill_level: profile.skill_level, role_title: profile.role_title } : null;
      },
      ...(department ? {
        consultRoleFromDiscord: async (guildId: string, userId: string) => {
          const guild = await client.guilds.fetch(guildId);
          // 付け替えた直後のロールを使うため、 キャッシュではなく取り直す。
          const member = await guild.members.fetch({ user: userId, force: true });
          const current = await departmentsRepo.find(department.id);
          return current ? consultRoleTitleOfMember(member, departmentConsultRoles(current)) : null;
        },
      } : {}),
      resolveUserDisplayName: async (guildId, userId) => {
        const guild = await client.guilds.fetch(guildId).catch(() => null);
        const member = await guild?.members.fetch(userId).catch(() => null);
        return member?.displayName ?? null;
      },
      botUserId: client.user?.id ?? "",
      concordiaUrl: deps.concordiaUrl,
      // このスレッドを持つ Bot インスタンス自身の子会社 id (本社なら null)。
      // /v1/delegation/invoke へ転送し、 spawn したセッションを正しい会社スコープに
      // 帰属させる (ownsSession の subsidiary-only 可視判定を壊さないため)。
      subsidiaryId,
      isLaunchUserAllowed: deps.isLaunchUserAllowed,
      notifyOwnerRequest,
      // 起動に要る情報 (関係プロジェクト / タスク内容 / 起動テンプレ) が投稿から取れない
      // ときは、平文の拒否で終わらせずスレッド内で聞き返す (2026-09-01 neco 指示 3、
      // テンプレ (モデル) の質問は 2026-09-02 neco 指示)。
      requestIntake: async (input) => {
        // template 質問には active + forum_tag のテンプレ一覧を選択肢として添える。
        // モデル質問は Test forum と同型の Fable/Opus/Sonnet/Sol/Terra + Effort
        // (2026-09-02 neco 指示)。 候補は delegation template から動的解決する。
        const allTemplates = input.missing.includes("template")
          ? (await delegationTemplateCache.get(deps.concordiaUrl, log)).templates
          : [];
        const forumChoices = forumModelChoices(allTemplates);
        const modelChoices = forumChoices.map((choice) => ({
          nick: choice.nick,
          label: choice.label,
          emoji: choice.emoji ?? undefined,
          defaultEffort: choice.defaultEffort,
        }));
        // モデル/Effort は機械的にサジェストして初期選択にする (2026-09-03 neco 指示):
        // 作業種別 (語彙) × Claude/Codex の残りコスト比 (週間残量 ÷ 残り日数) × Fable 使用量ゲート。
        // 残量取得は best-effort で、取れなければ Claude / Opus に倒す。
        const suggestion = forumChoices.length > 0
          ? await suggestForumModelFromUsage({
            title: input.title,
            body: input.body,
            choices: forumChoices,
            log,
          })
          : null;
        return requestForumSpawnIntake(
          {
            store: forumSpawnIntakes,
            postCard: async (threadId, content, components) => {
              const ch = await client.channels.fetch(threadId);
              if (!ch?.isThread()) throw new Error("intake thread unavailable");
              // `<@id>` は本文に出すが ping はしない (高頻度面の通知を増やさない §3.2)。
              await ch.send({ content, components, allowedMentions: { parse: [] } });
            },
            log,
          },
          {
            guildId: input.thread.guildId,
            threadId: input.thread.id,
            requesterUserId: input.requesterUserId,
            title: input.title,
            body: input.body,
            missing: input.missing,
            // 子会社は担当プロジェクトから選ばせる。 本社は候補を出さず自由記述で答えてもらう
            // (登録プロジェクトは select menu の上限 25 を超えるため)。
            projectChoices: department && department.projects.length > 0
              ? [...department.projects]
              : deps.subsidiary?.resolveProjects() ?? [],
            modelChoices,
            ...(suggestion ? { suggestion } : {}),
            ...(input.siteChoices ? { siteChoices: input.siteChoices } : {}),
            ...(input.consultationQuestion ? { consultationQuestion: input.consultationQuestion } : {}),
          },
        );
      },
      // 子会社 Bot は spawn 前に依頼本文をガードゲートへ通す (subsidiary-delegation §3.1)。
      guardInstruction: deps.subsidiary?.guardInstruction,
      guardAdvisoryPostClaims,
      // 子会社は担当プロジェクト外のスレッドから起動しない (subsidiary-delegation §3.4)。
      resolveSubsidiaryProjects: deps.subsidiary?.resolveProjects,
      consultIntakeVoucher,
      templates: async () => (await delegationTemplateCache.get(deps.concordiaUrl, log)).templates,
      selectTemplate: (input) => selectForumDelegationTemplate(
        (prompt, options) => deps.runHeadless(prompt, options),
        input,
      ),
      resolveProjectTarget: projectResolver.targetFromPost,
      // 素の spawn-session 経路 (2026-09-02〜) は delegation run を作らないため、
      // スレッドに紐付いた session channel の有無でも重複起動を判定する。
      renameThread: async (threadId, name) => {
        const ch = await client.channels.fetch(threadId);
        if (!ch?.isThread()) throw new Error("thread unavailable");
        await ch.setName(name);
      },
      // 拠点での起動は本社 runtime だけが渡す (子会社 Bot は連合 listener を持たない)。
      ...(!subsidiaryId && deps.routeRemoteSpawn ? { routeRemoteSpawn: deps.routeRemoteSpawn } : {}),
      // 関係プロジェクトの担当拠点での起動も本社だけ (2026-10-07 neco 指示)。
      ...(!subsidiaryId && deps.spawnSites ? { spawnSites: deps.spawnSites } : {}),
      hasExistingRun: async (triggeredBy) => {
        if (await delegationRepo.findRunByTriggeredBy(triggeredBy) !== null) return true;
        const parsed = parseForumSpawnTrigger(triggeredBy);
        if (!parsed) return false;
        const bound = await sessionChannelsRepo.findByChannelId(parsed.threadId);
        return bound?.status === "active";
      },
      postToThread: async (threadId, content) => {
        const webhook = await forumWebhooks.getForChannel(targetForumId);
        if (!webhook) throw new Error("Session forum webhook unavailable");
        const sent = await forumWebhooks.send(webhook, {
          content,
          threadId,
          username: process.env.CONCORDIA_DISCORD_FORUM_WEBHOOK_NAME?.trim() || "Concordia",
          ...(process.env.CONCORDIA_DISCORD_FORUM_WEBHOOK_AVATAR_URL?.trim()
            ? { avatarURL: process.env.CONCORDIA_DISCORD_FORUM_WEBHOOK_AVATAR_URL.trim() }
            : {}),
          allowedMentions: { parse: [] },
        });
        if (!sent) throw new Error("Session forum webhook post failed");
      },
      log,
    };
  };
  /** Session forum スレッドへの通常返信 (Cc の返信はすべて親 Forum webhook 経由)。 */
  const replyToForumThread = async (threadId: string, content: string): Promise<void> => {
    const ch = await client.channels.fetch(threadId).catch(() => null);
    const forumDeps = await forumSpawnDepsNow(ch?.isThread() ? ch.parentId : null);
    if (!forumDeps) throw new Error("Session forum is not ready");
    await forumDeps.postToThread(threadId, content);
  };
  // 不足情報の回答 (選択メニュー / スレッド返信) からの spawn 続行。 補完した本文と
  // 選択回答の override で実行部へ再入する。 タグ状態は実行時に取り直す
  // (回答の間の付け替えを取りこぼさない)。
  const resumeForumSpawnIntake = async (
    threadId: string,
    content: {
      title: string;
      body: string;
      template?: string;
      project?: string;
      model?: string;
      effort?: string;
      site?: string;
      /** 答えた人。 拠点へ渡すときの操作者 (スレッドの作成者ではない)。 */
      actorUserId: string;
    },
  ): Promise<void> => {
    const ch = await client.channels.fetch(threadId).catch(() => null);
    if (!ch?.isThread()) throw new Error("thread not found");
    const forumDeps = await forumSpawnDepsNow(ch.parentId);
    if (!forumDeps) throw new Error("Session forum is not ready");
    // 本社で起動してよいかは答えた人で決める (拠点行きは拠点の持ち主の照合で決まる)。
    await executeForumSpawn(forumDeps, toForumSpawnThread(ch), content, {
      hqAllowed: forumDeps.isLaunchUserAllowed?.(content.actorUserId) === true,
    });
  };
  const onThreadCreate = instrumentDiscord("threadCreate", (thread, newlyCreated) => {
    if (gatewayClosed || stopping || !newlyCreated) return;
    if (!inScope(thread.guildId)) return;
    if (isHideoutChannel(hideoutRepo, thread.guildId, thread)) return;
    if (choresDiscord?.handlesThread(thread)) {
      void choresDiscord.thread(thread).catch(error => log.warn(`chores forum intake failed thread=${thread.id}: ${String(error)}`));
      return;
    }
    void (async () => {
      const forumDeps = await forumSpawnDepsNow(thread.parentId);
      if (!forumDeps) return;
      await handleForumSpawnThread(forumDeps, toForumSpawnThread(thread));
    })().catch((error) => {
      log.warn(`forum-spawn handler failed thread=${thread.id}: ${(error as Error).message}`);
    });
  });
  client.on(Events.ThreadCreate, onThreadCreate);
  clientListenerCleanup.push(() => client.off(Events.ThreadCreate, onThreadCreate));

  const onDiscussionTypeUpdate = (before: AnyThreadChannel, after: AnyThreadChannel): void => {
    if (gatewayClosed || stopping || !inScope(after.guildId)) return;
    if (isHideoutChannel(hideoutRepo, after.guildId, after)) return;
    const current = toForumSpawnThread(after);
    const previous = { appliedTags: before.appliedTags, availableTags: current.availableTags };
    if (!shouldResumeForumSpawn(previous, current)) return;
    // タグの付け替えは誰が行ったかを確かめられないので、 この再開では拠点へ起動を渡さない (SPEC-FED-OWNER-CHECK)。
    void (async () => {
      const deps = await forumSpawnDepsNow(after.parentId);
      if (!deps) return;
      await handleForumSpawnThread(deps, current, { allowSiteRoute: false });
    })().catch(error => {
      log.warn(`forum-spawn type selection failed thread=${after.id}: ${String(error)}`);
    });
  };
  client.on(Events.ThreadUpdate, onDiscussionTypeUpdate);
  clientListenerCleanup.push(() => client.off(Events.ThreadUpdate, onDiscussionTypeUpdate));

  const onMessageReactionAdd = instrumentDiscord("reactionAddEvent", (reaction, user) => {
    if (gatewayClosed || stopping) return;
    if (!inScope(reaction.message.guildId)) return;
    if (isHideoutChannel(hideoutRepo, reaction.message.guildId, reaction.message.channel)) return;
    void measuredHandleReactionAdd(
      {
        reactionsRepo,
        messageMap,
        log,
        workflow: reactionWorkflow,
        isWorkflowUserAllowed: deps.isReactionWorkflowUserAllowed,
        // 子会社はセッションスレッドのリアクションだけを操作として扱う (neco 指示 2)。
        subsidiary: Boolean(deps.subsidiary),
        sessionChannels: sessionChannelsRepo,
        sessions: deps.sessionsRepo,
        repin: deps.repinSession,
      },
      reaction,
      user,
    ).catch((e) => {
      log.warn(`reaction add handler failed: ${(e as Error).message}`);
    });
  });
  const onMessageReactionRemove = instrumentDiscord("reactionRemoveEvent", (reaction, user) => {
    if (gatewayClosed || stopping) return;
    if (!inScope(reaction.message.guildId)) return;
    if (isHideoutChannel(hideoutRepo, reaction.message.guildId, reaction.message.channel)) return;
    void measuredHandleReactionRemove({ reactionsRepo, messageMap, log }, reaction, user).catch((e) => {
      log.warn(`reaction remove handler failed: ${(e as Error).message}`);
    });
  });

  // workflow.reaction が無効な間はリアクションを **購読しない** (受け取ってから捨てない)。
  // フラグは都度解決なので、 値が変わったら購読を張り替える。
  let reactionListenersAttached = false;
  function syncReactionListeners(): void {
    const shouldAttach = isWorkflowEnabled("reaction");
    if (shouldAttach === reactionListenersAttached) return;
    if (shouldAttach) {
      client.on(Events.MessageReactionAdd, onMessageReactionAdd);
      client.on(Events.MessageReactionRemove, onMessageReactionRemove);
      log.info("reaction listeners attached (workflow.reaction enabled)");
    } else {
      client.off(Events.MessageReactionAdd, onMessageReactionAdd);
      client.off(Events.MessageReactionRemove, onMessageReactionRemove);
      log.info("reaction listeners detached (workflow.reaction disabled)");
    }
    reactionListenersAttached = shouldAttach;
  }
  syncReactionListeners();
  // Slash command の application id / REST 成否と独立して live toggle を反映する。
  reactionListenerTimer = setInterval(syncReactionListeners, COMMAND_REGISTRATION_CHECK_MS);
  reactionListenerTimer.unref?.();
  const onInteractionCreate = instrumentDiscord("interactionCreate", (interaction) => {
    if (gatewayClosed || stopping) return;
    startInteractionAckProbe(interaction, recordDiscordInteractionAck);
    // 自分の guild 以外の interaction は無視。 これをしないと同一 token の本社/子会社
    // logical runtime が同じ interaction を二重 dispatch し、 片方が「Interaction has
    // already been acknowledged」/「Unknown interaction」になる。 また子会社 guild の
    // /spawn を本社 runtime が拾って本社側にセッションを作ってしまう。
    if (!inScope(interaction.guildId)) return;
    if (isHideoutChannel(hideoutRepo, interaction.guildId, interaction.channel)
      && (!interaction.isChatInputCommand() || interaction.commandName !== "hideout")) return;
    if (isMeetingLinkInteraction(interaction)) {
      void handleMeetingLinkInteraction(interaction, meetingLinks)
        .catch(() => log.warn("meeting respondent private reply failed"));
      return;
    }
    if (isDomainReviewNoteInteraction(interaction)) {
      void handleDomainReviewNoteInteraction(interaction, async (input) => {
        const result = await callConcordia<{ note_delivery: NoteDeliveryView }>(
          deps.concordiaUrl,
          "POST",
          `/v1/domain-review/answers/${input.answerId}/note-domain`,
          { platform: "discord", actor_id: input.actorId, choice: input.choice },
        );
        return "error" in result ? { error: String(result.error) } : result;
      }, log).catch((error) => log.warn(`domain-review note choice failed: ${String(error)}`));
      return;
    }
    if (deps.routeFederationIngress && isFederationQuestionInteraction(interaction)) {
      void handleFederationQuestionInteraction(interaction, deps.routeFederationIngress, log)
        .catch((error) => log.warn(`federation question interaction failed: ${String(error)}`));
      return;
    }
    if (dailyGoalDiscord?.handlesInteraction(interaction)) {
      void dailyGoalDiscord.interaction(interaction).catch((error) => log.warn(`daily goal interaction failed: ${String(error)}`));
      return;
    }
    if (sprintDialoguesDiscord?.handlesInteraction(interaction)) {
      void sprintDialoguesDiscord.interaction(interaction).catch(error => log.warn(`sprint dialogue choice failed: ${String(error)}`));
      return;
    }
    if (managementDiscord?.handlesInteraction(interaction)) {
      void managementDiscord.interaction(interaction).catch((error) => log.warn(`management interaction failed: ${String(error)}`));
      return;
    }
    if (humanRequestDiscord?.handlesInteraction(interaction)) {
      void humanRequestDiscord.interaction(interaction).catch((error) => log.warn(`human request interaction failed: ${String(error)}`));
      return;
    }
    if (choresDiscord?.handlesInteraction(interaction)) {
      void choresDiscord.interaction(interaction).catch((error) => log.warn(`chores interaction failed: ${String(error)}`));
      return;
    }
    if (pushWarning?.handles(interaction)) {
      void pushWarning.handle(interaction).catch(() => log.warn("push warning interaction failed"));
      return;
    }
    if (!layout) {
      // 起動/再起動直後は layout 未準備。 旧実装は黙って捨てて "This interaction failed"
      // に見えていた (spawn が効いたり効かなかったりする一因)。 明示的に案内する。
      if (interaction.isRepliable()) {
        void interaction.reply({ content: "Bot 起動処理中です。数秒後にもう一度お試しください。", ephemeral: true })
          .catch(() => { /* interaction expired; best-effort */ });
      }
      return;
    }
    void measuredDispatchInteraction(interaction, {
      backlogAdmission: deps.backlogAdmission,
      concordiaUrl: deps.concordiaUrl,
      sessionsRepo: deps.sessionsRepo,
      sessionChannelsRepo,
      pendingQuestionsRepo,
      testSurfacesRepo,
      // `/spawn` の team 候補・チャンネル起点のチーム帰属・task 候補の供給元。
      teams: teamsRepo,
      assignTeamRole: deps.teamRoleAssignments?.assign,
      teamGoalAnnouncements: {
        store: goalDeliveryStore,
        isActive: () => !gatewayClosed && !stopping && client.isReady() && activeGuild === interaction.guild,
      },
      memoria: spawnTaskSource,
      revisor: deps.revisor,
      answerQuestion: deps.answerQuestion,
      autoLoop,
      // AI の質問への回答は持ち主だけ (question-authorization.ts)。 トリアージ・自動ループの質問は
      // さらに管理者 (持ち主) が質問のチャンネルから答えたときだけ通す。
      authorizePendingQuestion: (row, reply) => mayAnswerQuestion(
        { questionSessionId: row.session_id, questionChannelId: row.discord_channel_id, userId: reply.user.id, channelId: reply.channelId },
        {
          isOwnerUser,
          canManageAutoLoop: autoLoop?.canManage,
          canRunTriage: () => !subsidiaryId && deps.actioTriage?.canRun() === true,
        },
      ),
      answerTriageQuestion: (body, actor) => deps.actioTriage
        ? answerTriageQuestion(deps.actioTriage, pendingQuestionsRepo, body, actor)
        : { ok: false, status: 404, error: "質問が見つかりません。" },
      answerAutoLoopQuestion: autoLoop
        ? (_sessionId, body) => answerAutoLoopQuestion(pendingQuestionsRepo, autoLoop.repository, body)
        : undefined,
      guild: interaction.guild!,
      layout,
      log,
      permissionActions,
      // Session forum spawn の不足情報 (関係プロジェクト / タスク内容) の質問と回答。
      forumSpawnIntakes,
      resumeForumSpawnIntake,
      replyToForumThread,
      checkDependencies: deps.checkDependencies,
      subsidiaryId,
      // 子会社の `/spawn` は担当プロジェクトへ閉じる (subsidiary-delegation §3.4)。
      resolveSubsidiaryProjects: deps.subsidiary?.resolveProjects,
      consultIntakeVoucher,
      // 拠点での起動は本社 Bot だけ (子会社 Bot は連合 listener を持たない)。
      ...(!subsidiaryId && deps.spawnSites ? { spawnSites: deps.spawnSites } : {}),
      isLaunchUserAllowed: deps.isLaunchUserAllowed,
      isOwnerUser,
      notifyOwnerRequest,
      isSessionControlUserAllowed,
      // プライベート相談。 子会社 Bot は自社のプロジェクトを持たない相談部署だけを扱う (tech-consultation.md §6)。
      consult: consultDeps,
      hideout: { service: hideoutService, channelPort: hideoutChannelPort },
      // バグバウンティの報告。 本社・子会社の両方で受ける (bug-bounty.md §3)。
      bounty: bountyDeps,
      isSessionEndUserAllowed: deps.isSessionEndUserAllowed,
      isKillSwitchUserAllowed: deps.isKillSwitchUserAllowed,
      // guild 側に残った登録から実行されうるので dispatch でも同じ判定を通す。
      isWorkflowEnabled,
      // Test Forum のマージボタンは `merge_pr`。 未注入なら handler 側で deny (fail-closed)。
      isMergeUserAllowed: deps.hasStaffCapability
        ? (userId) => deps.hasStaffCapability!(userId, "merge_pr")
        : undefined,
      // チームの一時停止 / 再開は「セッションを止められる役職」(session_end) に対応させる。
      isTeamSuspendUserAllowed: deps.hasStaffCapability
        ? (userId) => deps.hasStaffCapability!(userId, "session_end")
        : undefined,
      resolveWorkspaceRoots: deps.resolveWorkspaceRoots,
      // PR 操作パネル。実処理はリアクション経由と同じ口を使う。
      prOperations: deps.prOperations,
      // `/powershell` も本社 runtime だけ。
      ...(!deps.subsidiary && deps.powerShell ? { powerShell: deps.powerShell } : {}),
    }).catch((e) => {
      const age = interactionAgeMs(interaction);
      log.warn(
        `interaction handler failed id=${interaction.id} ${describeInteractionForLog(interaction)} ` +
        `age_ms=${age ?? "-"}: ${(e as Error).message}`,
      );
    });
  });
  client.on(Events.InteractionCreate, onInteractionCreate);
  clientListenerCleanup.push(() => client.off(Events.InteractionCreate, onInteractionCreate));

  const onClientError = (e: Error): void => log.error(`client error: ${e.message}`);
  const onClientWarn = (m: string): void => log.warn(`client warn: ${m}`);
  const onShardError = (e: Error, shardId: number): void => {
    if (shouldRestartDiscordBot("error")) {
      stopAfterGatewayInstability("gateway_error", `shard=${shardId}: ${e.message}`);
    }
  };
  const onShardDisconnect = (...[event, shardId]: ClientEvents[Events.ShardDisconnect]): void => {
    if (shouldRestartDiscordBot("disconnect")) {
      stopAfterGatewayInstability("gateway_disconnected", `shard=${shardId} code=${event.code} reason=${event.reason || "-"}`);
    }
  };
  const onShardReconnecting = (shardId: number): void => {
    // ShardReconnecting は discord.js が自力で resume する通常のライフサイクル
    // イベント。 ここで teardown すると一瞬のネットワーク揺らぎで bot が恒久停止
    // する (復帰経路なし) ため、 ログのみ残して resume に任せる。
    if (!shouldRestartDiscordBot("reconnecting")) {
      log.warn(`shard reconnecting shard=${shardId} (waiting for automatic resume)`);
    }
  };
  client.on(Events.Error, onClientError);
  client.on(Events.Warn, onClientWarn);
  client.on(Events.ShardError, onShardError);
  client.on(Events.ShardDisconnect, onShardDisconnect);
  client.on(Events.ShardReconnecting, onShardReconnecting);
  clientListenerCleanup.push(
    () => client.off(Events.Error, onClientError),
    () => client.off(Events.Warn, onClientWarn),
    () => client.off(Events.ShardError, onShardError),
    () => client.off(Events.ShardDisconnect, onShardDisconnect),
    () => client.off(Events.ShardReconnecting, onShardReconnecting),
  );

  const startupContextInflight = new Set<string>();
  // 起動時投稿と後追い delegation inject は別 event として並行に到着し得る。
  // pin 済み metadata を各実行直前に読み直せるよう、同一 session のタスク投稿は直列化する。
  const sessionTaskPostInflight = new Map<string, Promise<void>>();

  function queueSessionTaskPost(sessionId: string, post: () => Promise<void>): Promise<void> {
    const previous = sessionTaskPostInflight.get(sessionId) ?? Promise.resolve();
    const run = previous.catch(() => undefined).then(post);
    const tail = run.catch(() => undefined);
    sessionTaskPostInflight.set(sessionId, tail);
    void tail.finally(() => {
      if (sessionTaskPostInflight.get(sessionId) === tail) {
        sessionTaskPostInflight.delete(sessionId);
      }
    });
    return run;
  }

  async function routeEvent(ev: ConcordiaEvent, guild: import("discord.js").Guild): Promise<void> {
    if (gatewayClosed || stopping) {
      if (ev.type === "session.message" || ev.type === "chat.posted") {
        reportRelayDrop(relayDropRecorder, log, {
          sessionId: eventSessionId(ev), reason: "gateway_closed", path: "route",
          messageId: ev.type === "session.message" ? ev.message.id : ev.message_id,
        });
      }
      return;
    }
    // 投稿しないイベント (自動確認 session.stall_nudged など) は Discord 配信境界で落とす。
    // イベント自体は WS 購読者へ届く。
    if (isDiscordSilentEvent(ev.type)) return;
    if (ev.type === "consultation.safety_blocked") {
      // HQ administrator DM only: no consultation text or personal data enters a shared channel.
      if (subsidiaryId !== null) return;
      void (async () => {
        const admin = deps.resolveMentionUserId?.();
        if (!admin) throw new Error("consultation_security_admin_not_configured");
        const user = await client.users.fetch(admin);
        await user.send({ content: `Cc 相談ハーネスが操作をブロックしました。監査 ID: ${ev.audit_id}\n減点対象の判定・配信状況はハーネス監査記録を確認してください。`, allowedMentions: { parse: [] } });
        await new HarnessAuditRepo(deps.dbPort).setNotification(ev.audit_id, "sent");
      })().catch(async () => {
        log.error(`consultation safety administrator notification failed audit=${ev.audit_id}`);
        await new HarnessAuditRepo(deps.dbPort).setNotification(ev.audit_id, "failed");
      }).catch((error) => log.warn(`consultation safety notification state not saved audit=${ev.audit_id}: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "org_budget.owner_notice") {
      // 組織キー予算のしきい値の知らせ (org-key-budget.md §6.4)。 本社の Bot だけが持ち主へ DM で送る。 文は数値を持たない (J4)。
      if (subsidiaryId !== null) return;
      const owners = deps.ownerUserIds?.() ?? [];
      if (owners.length === 0) log.warn("org budget owner notice not delivered: no discord owner configured");
      for (const ownerId of owners) {
        void client.users.fetch(ownerId)
          .then((user) => user.send({ content: ev.text.slice(0, 1900), allowedMentions: { parse: [] } }))
          .catch((error) => log.warn(`org budget owner notice failed owner=${ownerId}: ${(error as Error).message}`));
      }
      return;
    }
    if (ev.type === "delegation.templates_changed") {
      log.info(
        `delegation template cache invalidated action=${ev.action} ` +
        `call_name=${ev.call_name ?? "-"} template_id=${ev.template_id ?? "-"}`,
      );
      void invalidateAndRefreshDelegationTemplateCache(deps.concordiaUrl, log)
        .then((templates) => log.info(`delegation template cache refreshed templates=${templates.length}`))
        .catch((e) => log.warn(`delegation template cache refresh after invalidate failed: ${(e as Error).message}`));
      return;
    }
    // error.reported は WebSocket / 本社ランタイム側で扱う。Discord にはリレーしない。
    if (ev.type === "error.reported") {
      return;
    }
    if (!layout || !webhooks) {
      if (ev.type === "session.message" || ev.type === "chat.posted") {
        reportRelayDrop(relayDropRecorder, log, {
          sessionId: eventSessionId(ev), reason: "no_layout", path: "route",
          messageId: ev.type === "session.message" ? ev.message.id : ev.message_id,
        });
      }
      return;
    }

    // subsidiary-only 可視: このイベントが対象とするセッションが Bot の scope 外なら無視する
    // (本社 Bot は子会社セッションを写さず、 子会社 Bot は自分のセッションのみ写す)。
    const evSid = eventSessionId(ev);
    if (evSid !== null && !await ownsSession(evSid)) {
      if (ev.type === "session.message" || ev.type === "chat.posted") {
        reportRelayDrop(relayDropRecorder, log, {
          sessionId: evSid, reason: "not_owned", path: "route",
          messageId: ev.type === "session.message" ? ev.message.id : ev.message_id,
        });
      }
      return;
    }

    if (ev.type === "session.started") {
      const state = await deps.readModel.getSessionRelayState(ev.session_id);
      const sessionId = ev.session_id;
      const testSurfaceId = readTestSurfaceId((await deps.sessionsRepo.findSession(sessionId))?.metadata ?? null);
      const testSurface = testSurfaceId ? await testSurfacesRepo.findOpen(testSurfaceId) : null;
      const delegationRun = state?.delegationRunId ? await delegationRepo.findRun(state.delegationRunId) : null;
      const forumSpawn = parseForumSpawnTrigger(delegationRun?.triggered_by);
      if (delegationRun && !layout.forumMode && (!forumSpawn || forumSpawn.guildId !== guild.id)) {
        log.info(
          `session.started delegation child: legacy layout has no TaskWorkflow surface session=${sessionId} ` +
          `run=${delegationRun.id} parent=${state?.delegationParentSessionId ?? "null"}`,
        );
        return;
      }
      void (async () => {
        try {
          const repoPath = state?.repoPath ?? ev.repo_path;
          const branch = state?.branch ?? ev.branch;
          // Forum spawn は素の spawn-session になり delegation run を作らない
          // (triggered_by 経由の対応付けが効かない)。 pending spawn が state に運んだ
          // 発火元チャンネルが自 guild の Session forum スレッドなら、 新しいスレッドを
          // 作らずそのスレッドへ紐付ける — 依頼者はそのまま同じスレッドで対話する
          // (2026-09-02 neco 指示)。 /spawn をテキストチャンネルから打った場合等、
          // 発火元が Session forum のスレッドでないものは従来どおり新規作成。
          // 部署フォーラムの投稿から起動したセッションは、 その部署のフォーラムのスレッドに紐付く
          // (departments.md §9.3)。 部署に属さない・既定部署なら Session フォーラム。
          const spawnForumId = await sessionDepartmentForumId(sessionId, layout.sessionForumId);
          const sourceForumThread = await resolveForumSpawnSourceThread(
            { guild, sessionForumId: spawnForumId },
            {
              hasDelegationRun: Boolean(state?.delegationRunId),
              hasTestSurface: testSurface !== null,
              sourceGuildId: state?.sourceDiscordGuildId,
              sourceChannelId: state?.sourceDiscordChannelId,
            },
          );
          const targetForumThreadId = forumSpawn?.threadId ?? sourceForumThread?.threadId ?? null;
          // プライベート相談のセッションは相談のチャンネルそのものに結ぶ。 Session フォーラム・部署フォーラムには
          // スレッドを作らない (tech-consultation.md §4)。
          const privateConsultation = !delegationRun && !testSurface
            && state?.sourceDiscordGuildId === guild.id && state?.sourceDiscordChannelId
            ? await privateConsultationsRepo.findByChannel(state.sourceDiscordChannelId)
            : null;
          if (privateConsultation?.channel_id) {
            await bindPrivateConsultSession({ guild, repo: sessionChannelsRepo, webhooks, log }, {
              sessionId,
              channelId: privateConsultation.channel_id,
              provider: ev.provider ?? null,
              viewerIds: (await privateConsultationsRepo.members(privateConsultation.id)).map((member) => member.platform_user_id),
            });
            await privateConsultationsRepo.setSession(privateConsultation.id, sessionId);
          } else if (testSurface) {
            await bindForumSpawnSession(
              {
                guild,
                sessionForumId: layout.testForumId,
                repo: sessionChannelsRepo,
                webhooks,
                log,
              },
              {
                sessionId,
                threadId: testSurface.thread_id,
                provider: ev.provider ?? null,
                repoPath,
                branch,
                callName: "test-workflow",
                state,
              },
            );
            await testSurfacesRepo.markTesting(testSurface.id, sessionId, repoPath);
            const updated = await testSurfacesRepo.findOpen(testSurface.id);
            // 操作面の描き替えに失敗しても、 セッション自体の登録 (transcript replay /
            // 状態カード) は続ける。 次の reconcile で操作面は貼り直される。
            if (updated?.controls_message_id) {
              await refreshTestForumControls(guild, updated).catch((e: unknown) =>
                log.warn(`test-forum controls refresh failed surface=${testSurface.id}: ${(e as Error).message}`));
            }
            log.info(`test-forum bound session=${sessionId} surface=${testSurface.id}`);
          } else if (targetForumThreadId) {
            await bindForumSpawnSession(
              {
                guild,
                sessionForumId: spawnForumId,
                repo: sessionChannelsRepo,
                webhooks,
                log,
              },
              {
                sessionId,
                threadId: targetForumThreadId,
                provider: ev.provider ?? null,
                repoPath,
                branch,
                callName: delegationRun?.call_name ?? state?.roleLabel ?? null,
                state,
                // 部署の出力方針でセッション情報を止めたら 1 行の簡易表示にする (departments.md §9.4)。
                minimalSurface: !await sessionOutputEnabled(sessionId, "session_info_card"),
              },
            );
            // フォーラム投稿を正式な指示として再注入する (2026-09-02 neco 指示: 投稿内容が
            // 無視されることがある)。spawn 時に確定・保存したタスク本文を使い、承認後の
            // starter 編集で未承認内容が混入しないようにする。通常の inject 経路には
            // submit watchdog があり、初回 prompt と同内容の重複到達は許容する。
            if (sourceForumThread && !delegationRun) {
              try {
                const startupTaskText = state?.startupTaskText?.trim();
                if (startupTaskText) {
                  emitSessionInject(
                    sessionId,
                    startupTaskText,
                    "forum-spawn:starter",
                  );
                }
              } catch (e) {
                log.warn(`forum-spawn starter re-inject failed session=${sessionId}: ${(e as Error).message}`);
              }
            }
          } else {
            const surface = resolveForumSessionSurface(layout, delegationRun?.id);
            const teamId = (await deps.sessionsRepo.findSession(sessionId))?.team_id ?? null;
            const runtimeTeamId = await teamOwnership.ownsNow(teamId) ? teamId : null;
            const surfaceLayout = {
              ...layout,
              sessionForumId: await resolveTeamSessionForumId(
                teamsRepo,
                runtimeTeamId,
                surface.label === "TaskWorkflow" ? "task" : "session",
                surface.label === "TaskWorkflow" ? surface.forumId : await sessionDepartmentForumId(sessionId, surface.forumId),
              ),
            };
            await onSessionRegistered(
              { guild, layout: surfaceLayout, repo: sessionChannelsRepo, log, webhooks, readWorkPhase },
              {
                sessionId,
                agentType: ev.provider ?? null,
                delegationEmoji: state?.delegationEmoji ?? null,
                roleLabel: delegationRun?.call_name ?? state?.roleLabel ?? null,
                repoPath,
                branch,
                model: state?.model ?? null,
                effortLevel: state?.effortLevel ?? null,
                fastMode: state?.fastMode ?? null,
                currentTask: state?.currentTask ?? delegationRun?.call_name ?? null,
                projectCodes: projectResolver.codesForRepos(readActiveRepos(state)),
                surfaceLabel: surface.label,
                delegationRunId: surface.delegationRunId,
                webhookName: state?.webhookName ?? null,
                webhookAvatarUrl: state?.webhookAvatarUrl ?? null,
              },
            );
            if (delegationRun) {
              log.info(`task-workflow bound session=${sessionId} run=${delegationRun.id}`);
            }
          }
          const sessionSurface = await sessionChannelsRepo.findBySessionId(sessionId);
          const needsStartupTaskPost = Boolean(state?.startupTaskText && !state.taskPosted);
          const needsStartupContextPost = !state?.startupContextPosted;
          const startupTaskText = state?.startupTaskText;
          const webhookPool = webhooks;
          // 部署の出力方針で Cc の指令の転記を切った部署はタスク本文と起動時 Inject を出さず、
          // 起動者へのメンションだけを出す (departments.md §9.4、 2026-10-10 neco 指示)。
          // タスク本文と起動コンテキストの成功は独立して記録する。前者だけが失敗しても
          // 後者の投稿済みフラグによって再試行不能にしてはいけない。
          const startupPosts = planStartupPosts({
            injectTranscript: await sessionOutputEnabled(sessionId, "inject_transcript"),
            needsTaskPost: needsStartupTaskPost,
            needsContextPost: needsStartupContextPost,
            startupTaskText,
            startupInjectText: state?.startupInjectText,
            requesterUserId: state?.requesterDiscordUserId,
          });
          if (
            sessionSurface
            && (startupPosts.taskPost || startupPosts.contextPost)
            && !startupContextInflight.has(sessionId)
            && webhookPool
          ) {
            startupContextInflight.add(sessionId);
            try {
              // タスク本文が先。 pin する 1 通目が thread の先頭に来るようにする。
              if (startupPosts.taskPost && startupTaskText) {
                await queueSessionTaskPost(sessionId, async () => {
                  const latestState = await deps.readModel.getSessionRelayState(sessionId);
                  const taskPosted = await postSessionTaskBody({
                    sessionId,
                    channelId: sessionSurface.channel_id,
                    kind: "startup",
                    taskText: startupTaskText,
                    stagedPending: latestState?.stagedInjection === true
                      && latestState.stagedFollowupDelivered !== true,
                    alreadyPinned: latestState?.taskPinned === true,
                    webhooks: webhookPool,
                    sessionsRepo: deps.sessionsRepo,
                    pin: pinChannelMessage,
                    log,
                  });
                  if (!taskPosted) log.warn(`session task post failed session=${sessionId}`);
                });
              }
              if (startupPosts.contextPost) {
                const posted = await postSessionStartupContext({
                  sessionId,
                  context: {
                    requesterUserId: state?.requesterDiscordUserId ?? null,
                    startupInjectText: startupPosts.includeInject ? state?.startupInjectText ?? null : null,
                    surfaceLabel: delegationRun ? "TaskWorkflow" : "Session",
                    sessionChannelId: sessionSurface.channel_id,
                    sourceGuildId: state?.sourceDiscordGuildId ?? forumSpawn?.guildId ?? null,
                    sourceChannelId: state?.sourceDiscordChannelId ?? forumSpawn?.threadId ?? null,
                  },
                  webhooks,
                  sessionsRepo: deps.sessionsRepo,
                });
                if (!posted) log.warn(`session startup context post failed session=${sessionId}`);
              }
            } finally {
              startupContextInflight.delete(sessionId);
            }
          }
          // channel 作成前に届いて「永続化のみ」になった frame を埋め戻す。
          // watermark (maxId) は channel 行作成後に取る — これ以降の frame は
          // relay gate を通ってライブ配信されるので replay 対象から外れる。
          if (deps.transcriptLogs) {
            const upToId = await deps.transcriptLogs.maxId(sessionId);
            await replayPersistedTranscript(
              { transcriptLogs: deps.transcriptLogs, log },
              sessionId,
              upToId,
            );
          }
          await upsertStatusCardForSession({
            guild,
            layout,
            configRepo,
            sessionChannelsRepo,
            readModel: deps.readModel,
            log,
          }, sessionId, { allowCreate: true });
          // 状態カード作成後、セッションチャンネルの topic を状態カードリンクにする。
          const statusChannelId = getStatusChannelId(configRepo, sessionId);
          if (statusChannelId) {
            const sessionRow = await sessionChannelsRepo.findBySessionId(sessionId);
            if (sessionRow) {
              await updateSessionSurfaceMetadata(
                { guild, layout, repo: sessionChannelsRepo, log, webhooks },
                {
                  sessionId,
                  repoPath,
                  branch,
                  model: state?.model ?? null,
                  effortLevel: state?.effortLevel ?? null,
                  fastMode: state?.fastMode ?? null,
                  statusCardChannelId: statusChannelId,
                  surfaceLabel: delegationRun ? "TaskWorkflow" : "Session",
                  delegationRunId: delegationRun?.id ?? null,
                },
              ).catch((e: unknown) => log.warn(`session-forum: starter update failed ${sessionId}: ${(e as Error).message}`));
              const ch = guild.channels.cache.get(sessionRow.channel_id);
              if (ch && ch.type === ChannelType.GuildText) {
                await ch.edit({
                  topic: `https://discord.com/channels/${guild.id}/${statusChannelId}`,
                  reason: `session status card link for ${sessionId}`,
                }).catch((e: unknown) => log.warn(`session-channel: topic link failed ${sessionId}: ${(e as Error).message}`));
              }
            }
          }
        } catch (e) {
          log.warn(`session.started handler failed ${sessionId}: ${(e as Error).message}`);
        }
      })();
      return;
    }
    // model / effort の task-change 再評価は契約 lifecycle (LLM tier + runtime 反映) に
    // 吸収された (contract-absorb-model-review)。 単発 mreview ダイアログは撤去済み。
    if (ev.type === "director.step_changed") {
      // 目標面の状態カードを工程遷移で更新する。所有外の bot は永続位置にも触れない。
      queueDirectorStatusCardUpdate(guild, ev.case_id);
      return;
    }
    if (ev.type === "director.plan_submitted") {
      void (async () => {
        const card = renderPlanCard({ caseId: ev.case_id, version: ev.version, markdown: ev.markdown });
        // プラン設計カードはチームの目標面へ (teams.md §2)。 case の team_id を正とし、
        // 未設定ならセッションの team_id で引く。 どちらも無ければ現行どおりセッション面へ。
        const candidateTeamId = (await ingressDirectorRepo.findCase(ev.case_id))?.team_id ?? null;
        const caseTeamId = await teamOwnership.ownsNow(candidateTeamId) ? candidateTeamId : null;
        const channelId = (caseTeamId ? await resolveTeamCardChannel(teamsRepo, caseTeamId, "director-plan") : null)
          ?? await teamCardChannelForSession(ev.target_session_id, "director-plan");
        // フェーズ文脈索引: プランカードの message id を metadata に残す (探索なしで索引を組む)。
        const teamMessageId = await postToTeamSurface(guild, channelId, { ...card, allowedMentions: { parse: [] } });
        if (teamMessageId) {
          await recordPlanCardMessageId(deps.sessionsRepo, ev.target_session_id, teamMessageId, log);
          return;
        }
        const client = await webhooks.getForSession(ev.target_session_id);
        if (!client) return;
        const sent = await webhooks.send(client, { ...card, username: "Cc plan gate" });
        await recordPlanCardMessageId(deps.sessionsRepo, ev.target_session_id, sent?.id, log);
      })().catch(error => log.warn(`plan card failed: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "team.created") {
      void (async () => {
        // 新しいチームは写しにまだ無いので DB で所有を確かめる (確かめた結果は写しへ入る)。
        if (!await teamOwnership.ownsNow(ev.team_id)) return;
        // パネル更新をチーム面 provisioning / 監査投稿の成否に依存させない。
        teamAdminRefresh?.();
        await ensureTeamDiscordLayout({
          guild,
          db: deps.dbPort,
          teamId: ev.team_id,
          name: ev.name,
        });
        await postTeamAuditCard(
          { guild, teamsRepo, log, subsidiary: Boolean(deps.subsidiary) },
          { kind: "created", eventId: ev.event_id, teamId: ev.team_id, name: ev.name, slug: ev.slug, ts: ev.ts },
        );
      })().catch((error) => log.warn(`team provision failed: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "team.changed") {
      void (async () => {
        if (!await teamOwnership.ownsNow(ev.team_id)) return;
        // suspended_at の反映を、無関係なチーム面 provisioning の完了まで待たせない。
        teamAdminRefresh?.();
        const team = await teamsRepo.find(ev.team_id);
        if (team) {
          await ensureTeamDiscordLayout({
            guild,
            db: deps.dbPort,
            teamId: team.id,
            name: team.name,
          });
        }
        await postTeamAuditCard(
          { guild, teamsRepo, log, subsidiary: Boolean(deps.subsidiary) },
          { kind: "changed", eventId: ev.event_id, teamId: ev.team_id, fields: ev.fields, ts: ev.ts },
        );
      })().catch((error) => log.warn(`team provision update failed team=${ev.team_id}: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "discord.private_channel.requested") {
      void privateChannelProvisioner?.provision(ev.private_channel_id)
        .catch((error) => log.warn(`private channel provision failed id=${ev.private_channel_id}: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "discord.test_forum.purge_closed_requested") {
      // その会社の Bot だけが自社の Test フォーラムを掃除する (子会社 Bot は token を共有するので会社で絞る)。
      if (ev.subsidiary_id !== (subsidiaryId ?? null)) return;
      void purgeClosedTestThreads({ guild, surfaces: testSurfacesRepo, log })
        .catch((error) => log.warn(`test forum purge failed: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "consultation.channel_restore_requested") {
      // 相談の会社の Bot だけが作り直す (子会社 Bot は token を共有するので会社で絞る)。
      if (ev.subsidiary_id !== (subsidiaryId ?? null)) return;
      void restoreConsultChannel({
        guild,
        store: privateConsultationsRepo,
        categoryStore: privateCategoryStore,
        sessionMessages: new SessionMessagesRepo(deps.dbPort),
        log,
      }, ev.consultation_id, ev.mode)
        .then((result) => { if (result !== "restored" && result !== "reposted" && result !== "finished") log.warn(`consultation channel restore skipped consultation=${ev.consultation_id} reason=${result}`); })
        .catch((error) => log.warn(`consultation channel restore failed consultation=${ev.consultation_id}: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "consultation.proposed") {
      // 公開候補の判断カードは相談チャンネルの中にだけ出す (CC-CONSULT-INV-04)。
      // 公開候補は本社だけ (子会社は wrap を出さない、 tech-consultation.md §6)。
      if (subsidiaryId) return;
      void (async () => {
        const publication = await consultationPublicationsRepo.find(ev.publication_id);
        const channel = await guild.channels.fetch(ev.channel_id).catch(() => null);
        if (!publication || !channel || channel.type !== ChannelType.GuildText) return;
        const card = buildPublicationCard(publication, { tabulaReady: ev.tabula_ready });
        const message = await channel.send({ ...card, allowedMentions: { parse: [] } });
        await consultationPublicationsRepo.setCardMessage(publication.id, message.id);
      })().catch((error) => log.warn(`publication card post failed publication=${ev.publication_id}: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "department.changed") {
      if (ev.subsidiary_id !== (subsidiaryId ?? null)) return;
      // 既定部署の付け外し・改名・廃止で Session フォーラムの名前が変わる (departments.md §9.2)。
      void (async () => {
        await guild.channels.fetch();
        layout = await ensureDiscordLayout(guild, configRepo, await resolveLayoutOpts());
      })().catch((error) => log.warn(`session forum name sync failed department=${ev.department_id}: ${(error as Error).message}`));
      // 作成・改名・復帰で部署フォーラムを用意し直す。 廃止はフォーラムを残すだけ。
      if (ev.action === "archived") return;
      void (async () => {
        const department = await departmentsRepo.find(ev.department_id);
        if (department) await provisionDepartmentForum(guild, department);
      })()
        .catch((error) => log.warn(`department forum provision failed department=${ev.department_id}: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "staff.access_changed" && ev.platform === "discord") {
      // 名簿の昇格・降格・削除を、再起動を待たず全所属チームへ反映する。
      // 1 チームの Discord 障害で他チームの権限同期まで止めない。
      managementAccessSyncQueue = managementAccessSyncQueue.then(async () => {
        await Promise.all((await teamsRepo.listForSubsidiary(subsidiaryId)).map((team) =>
          ensureTeamDiscordLayout({
            guild,
            db: deps.dbPort,
            teamId: team.id,
            name: team.name,
          }).catch((error) => log.warn(
            `team management access sync failed team=${team.id}: ${(error as Error).message}`,
          )),
        ));
      }).catch((error) => log.warn(
        `team management access sync scheduling failed: ${(error as Error).message}`,
      ));
      return;
    }
    if (ev.type === "team.card_requested") {
      void (async () => {
        if (!await teamOwnership.ownsNow(ev.team_id)) return;
        await postTeamCard(
          { guild, teamsRepo, log, subsidiary: Boolean(deps.subsidiary) },
          { teamId: ev.team_id, kind: ev.kind, title: ev.title, body: ev.body },
        );
      })().catch((error) => log.warn(`team card post failed team=${ev.team_id}: ${(error as Error).message}`));
      return;
    }
    if (ev.type === "session.lost") {
      channelWorkState?.clear(ev.session_id);
      void workingPost?.clear(ev.session_id);
      forgetContextPostState(ev.session_id);
      void closePrivateConsultationOf(ev.session_id)
        .catch((error) => log.warn(`consultation close lookup failed session=${ev.session_id}: ${(error as Error).message}`));
      void onSessionStatusChanged({ guild, layout, repo: sessionChannelsRepo, log }, { sessionId: ev.session_id, status: "lost" });
      // lost = wrapper の heartbeat が止まった (端末を閉じた等で実質終了)。 状態カードは
      // グレーで残さず即削除する。 旧実装は upsert でグレー化して残し、 削除は 1 時間ごとの
      // reconcileLostStatusCards 任せだったため「終わったセッションのカードが最大 1h 居座る」
      // 状態だった。 もし lost から復帰 (resume) すれば session.started で新規カードが立つ。
      void deleteSessionStatusCard({ guild, configRepo, log }, ev.session_id)
        .catch((e) => log.warn(`status-card delete on lost failed session=${ev.session_id}: ${(e as Error).message}`));
      return;
    }
    if (ev.type === "session.ended") {
      channelWorkState?.clear(ev.session_id);
      void workingPost?.clear(ev.session_id);
      forgetContextPostState(ev.session_id);
      void closePrivateConsultationOf(ev.session_id)
        .catch((error) => log.warn(`consultation close lookup failed session=${ev.session_id}: ${(error as Error).message}`));
      void onSessionStatusChanged({ guild, layout, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined }, { sessionId: ev.session_id, status: "ended" });
      // End-Session: 会話チャンネル削除 (onSessionStatusChanged) に加え、状態カードも削除する。
      void deleteSessionStatusCard({ guild, configRepo, log }, ev.session_id)
        .catch((e) => log.warn(`status-card delete on ended failed session=${ev.session_id}: ${(e as Error).message}`));
      return;
    }
    // stat.collected での状態カード更新は撤去 (更新は 10 分毎の定期 tick のみ)。
    if (ev.type === "pr.changed") {
      // ingest / reconcile で PR キューが動いたら pr-queue チャンネルを即時更新.
      prQueueRefresh?.();
      // 一覧の読み取りキャッシュは定期 reconcile の重複取得を畳むためのもの。
      // 「今変わった」 契機では鮮度が意味を持つので、 取り直させてから走らせる。
      deps.revisorTestWorkflow?.invalidateReads?.(ev);
      void testForumRefresh?.("pr.changed");
      return;
    }
    if (ev.type === "delegation.run_changed") {
      const parentSessionId = ev.parent_session_id;
      if (!parentSessionId || !await isActiveDiscordSession(parentSessionId)) return;
      void upsertStatusCardForSession({
        guild,
        layout,
        configRepo,
        sessionChannelsRepo,
        readModel: deps.readModel,
        log,
      }, parentSessionId).catch((e) => {
        log.warn(`delegation status-card refresh failed session=${parentSessionId}: ${(e as Error).message}`);
      });
      // 起動できた委託の投稿へ、親の面から辿れるリンクを 1 回だけ貼る。
      void (async () => {
        const run = await delegationRepo.findRun(ev.run_id);
        if (!run) return;
        await postDelegationThreadLink(
          {
            guildId: guild.id,
            sessionChannelsRepo,
            configRepo,
            post: async (channelId, content) => {
              const channel = await guild.channels.fetch(channelId).catch(() => null);
              // resolved = 投稿成功という port 契約。取得失敗を成功扱いすると marker だけが
              // 永続化され、以後の status event でもリンクを再試行できなくなる。
              if (!channel?.isTextBased()) {
                throw new Error(`delegation parent channel unavailable: ${channelId}`);
              }
              await channel.send({ content, allowedMentions: { parse: [] } });
            },
            log,
          },
          {
            runId: ev.run_id,
            status: ev.status,
            parentSessionId,
            childSessionId: run.child_session_id,
            label: run.call_name,
          },
        );
      })().catch((e) => log.warn(`delegation thread link failed run=${ev.run_id}: ${(e as Error).message}`));
      return;
    }
    if (ev.type === "taskflow.user_decision") {
      if (!await isActiveDiscordSession(ev.target_session_id)) return;
      void (async () => {
        const message = buildTaskflowDecisionMessage({
          text: ev.text,
          mentionUserId: ev.mention_user_id,
        });
        // 判断ログはチームの direction 面へ (teams.md §2)。 チーム未設定・面欠落は
        // 現行どおりセッション webhook へ。 username は webhook 専用なので面送信では外す。
        const { username: _username, ...channelPayload } = message;
        const channelId = await teamCardChannelForSession(ev.target_session_id, "decision-log");
        if (await postToTeamSurface(guild, channelId, channelPayload)) return;
        const client = await webhooks.getForSession(ev.target_session_id);
        if (!client) return;
        await webhooks.send(client, message);
      })().catch((e) => log.warn(`taskflow decision post failed: ${(e as Error).message}`));
      return;
    }
    if (ev.type === "chat.posted" || ev.type === "session.message") {
      handleEgressEvent({
        guild,
        layout,
        webhooks,
        readModel: deps.readModel,
        sessionChannelsRepo,
        messageMap,
        deliveryRepo: sessionMessageDeliveryRepo,
        messageOptimizationEnabled: env.messageOptimizationEnabled,
        drops: (event) => reportRelayDrop(relayDropRecorder, log, event),
        resolveWorkspaceRoots: deps.resolveWorkspaceRoots,
        // ready の報告用プライベートチャンネルへの明示投稿を通す (private-channels.md §4)。
        isReadyPrivateChannel: (channelId) => privateChannelsRepo.isReadyChannel(channelId),
        // 部署の出力方針 (途中の発言・Cc の指令の転記、 departments.md §9.4)。
        relayOutputPolicy: async (sessionId) => ({
          intermediate: await sessionOutputEnabled(sessionId, "intermediate"),
          injectTranscript: await sessionOutputEnabled(sessionId, "inject_transcript"),
        }),
        onSessionMessagePosted,
        log,
      }, ev);
      // canonical message の配送中も「作業中」を維持する。解除は egress が実際の投稿成功を
      // 通知した後だけ行う。chat.posted は出力の別経路なので作業開始シグナルにしない。
      if (ev.type === "session.message" && await isActiveDiscordSession(ev.target_session_id)) {
        channelWorkState?.noteProgress(ev.target_session_id);
        // 分類器に止められたコマンドを人間依頼チャンネルへ (自 guild のセッションだけ)。
        void humanRequestDiscord?.onSessionMessage({
          sessionId: ev.target_session_id,
          messageId: ev.message.id,
          authorType: ev.message.author_type,
          content: ev.message.content,
        }).catch((error) => log.warn(`human request post failed: ${String(error)}`));
      }
      // 指示 (Discord inject) → canonical message が動いた最初のタイミングで ✅ を付ける。
      // takeInjectAck は delete-on-read なので、 後続メッセージや codex prompt 経路と
      // 二重に付かない。 Enter 未送信で出力がなければ ✅ は付かない。
      if (ev.type === "session.message") {
        const ack = takeInjectAck(ev.target_session_id);
        if (ack) {
          void (async () => {
            try {
              const channel = guild.channels.cache.get(ack.channelId);
              if (!channel || (channel.type !== ChannelType.GuildText && channel.type !== ChannelType.PublicThread)) return;
              const m = await channel.messages.fetch(ack.messageId);
              await m.react("✅");
            } catch (e) {
              log.warn(`inject-ack: react failed session=${ev.target_session_id}: ${(e as Error).message}`);
            }
          })();
        }
      }
      return;
    }
    if (ev.type === "session.event" && ev.kind === "prompt") {
      // 指令を受け付けた = 作業開始。出力が来る前から「作業中」タグを付ける。
      const prompt = await deps.readModel.getSessionPromptEvent(ev.session_id);
      if (!prompt) return;
      const row = await sessionChannelsRepo.findBySessionId(ev.session_id);
      if (!isActiveRelayTarget(prompt.status, row?.status ?? null)) return;
      channelWorkState?.noteProgress(ev.session_id);
      const source = prompt.source;
      // Prompt 本文は canonical session.message が唯一の egress 経路。
      // ここでは Discord inject の受領リアクションだけを処理する。
      if (parseInjectSource(source).platform === "discord" || source === "discord-enter" || source === "discord-enter-fallback") {
        // Prompt が受理されたら、保留中の ✅ を 1 回だけ付ける。
        const ack = takeInjectAck(ev.session_id);
        if (ack) {
          void (async () => {
            try {
              const channel = guild.channels.cache.get(ack.channelId);
              if (!channel || (channel.type !== ChannelType.GuildText && channel.type !== ChannelType.PublicThread)) return;
              const m = await channel.messages.fetch(ack.messageId);
              await m.react("✅");
            } catch (e) {
              log.warn(`inject-ack: codex react failed session=${ev.session_id}: ${(e as Error).message}`);
            }
          })();
        }
      }
      return;
    }
    if (ev.type === "session.event" && ev.kind === "title_renamed") {
      const titleEvent = await deps.readModel.getSessionTitleEvent(ev.session_id);
      if (!await isActiveDiscordSession(ev.session_id)) return;
      if (titleEvent) {
        // 相談のスレッド・チャンネルはタイトルを変えない (2026-10-06 neco 指示)。
        if (await isConsultationSession(ev.session_id)) return;
        // title-suggestion (AI 自動) はチャンネル名を変えない。手動/リアクション rename のみ反映。
        const forceRename = titleEvent.source !== "title-suggestion";
        void onSessionTitleChanged(
          { guild, layout, repo: sessionChannelsRepo, log, readWorkPhase },
          {
            sessionId: ev.session_id,
            title: titleEvent.title,
            agentType: titleEvent.provider,
            forceRename,
            projectCodes: projectResolver.codesForRepos(readActiveRepos(await deps.readModel.getSessionRelayState(ev.session_id))),
          },
        );
      }
      return;
    }
    if (ev.type === "session.event" && ev.kind === "branch_changed") {
      const state = await deps.readModel.getSessionRelayState(ev.session_id);
      if (!state) return;
      const delegationRun = state.delegationRunId ? await delegationRepo.findRun(state.delegationRunId) : null;
      void updateSessionSurfaceMetadata(
        { guild, layout, repo: sessionChannelsRepo, log, webhooks },
        {
          sessionId: ev.session_id,
          repoPath: state.repoPath,
          branch: state.branch,
          model: state.model,
          effortLevel: state.effortLevel,
          fastMode: state.fastMode,
          statusCardChannelId: getStatusChannelId(configRepo, ev.session_id),
          surfaceLabel: delegationRun ? "TaskWorkflow" : "Session",
          delegationRunId: delegationRun?.id ?? null,
        },
      ).catch((e) => log.warn(`session-forum: branch update failed ${ev.session_id}: ${(e as Error).message}`));
      return;
    }
    if (ev.type === "session.event" && ev.kind === "lictor.active_repo.changed") {
      const state = await deps.readModel.getSessionRelayState(ev.session_id);
      if (!state || !await isActiveDiscordSession(ev.session_id)) return;
      if (await isConsultationSession(ev.session_id)) return;
      void onSessionTitleChanged(
        { guild, layout, repo: sessionChannelsRepo, log, readWorkPhase },
        {
          sessionId: ev.session_id,
          title: state.currentTask ?? "session",
          agentType: state.provider,
          projectCodes: projectResolver.codesForRepos(readActiveRepos(state)),
        },
      );
      return;
    }
    // task_update での状態カード即時更新は撤去 (更新は 10 分毎の定期 tick のみ)。
    if (ev.type === "question.posted") {
      // 委託子の面が無い/非アクティブでも、 親 (委託元) の面が生きていれば捨てない。
      const deliverable = await isActiveDiscordSession(ev.target_session_id)
        || (ev.parent_session_id ? await isActiveDiscordSession(ev.parent_session_id) : false);
      if (!deliverable) return;
      void postQuestion({
        guild,
        sessionChannelsRepo,
        pendingQuestionsRepo,
        log,
        isActiveSession: isActiveDiscordSession,
        // ask_human / 契約質問カードはチームの direction 面へ (teams.md §2)。
        resolveTeamChannelId: (sessionId) => teamCardChannelForSession(sessionId, "question"),
        recordQuestionMessageId: (sessionId, messageId) =>
          recordQuestionCardMessageId(deps.sessionsRepo, sessionId, messageId, log),
      }, withoutRequesterMention(ev, await deps.suppressQuestionMention?.(ev.target_session_id) === true));
      return;
    }
    if (ev.type === "session.permission_request") {
      if (!resolvePermissionRequestsEnabled()) return;
      if (!await isActiveDiscordSession(ev.target_session_id)) return;
      void postPermissionRequest({ guild, sessionChannelsRepo, permissionActions, log }, ev)
        .catch((e) => log.warn(`permission request post failed session=${ev.target_session_id}: ${(e as Error).message}`));
      return;
    }
    if (ev.type === "question.answered") {
      // Genius の自動回答などボタンを通らない回答も、カードを回答済みに閉じる (人の回答はハンドラが閉じる)。
      if (!ev.answered_by || !await isActiveDiscordSession(ev.target_session_id)) return;
      void markQuestionMessageAnswered({ guild, sessionChannelsRepo, pendingQuestionsRepo, log }, ev);
      return;
    }
    if (ev.type === "question.resolved") {
      if (!await isActiveDiscordSession(ev.target_session_id)) return;
      // picker がローカル回答で解決 → 投稿済み質問のボタンを外す（再クリック防止）。
      void resolveQuestionMessage({ guild, sessionChannelsRepo, pendingQuestionsRepo, log }, ev);
      return;
    }
    if (ev.type === "session.human_todos_changed") {
      // 人間のやることの初出・変化・解消。 変化が無い周は control 側で発行しない。
      if (!await isActiveDiscordSession(ev.target_session_id) || !webhooks) return;
      void postHumanTodoChange({
        webhooks,
        sessions: deps.sessionsRepo,
        channelIdForSession: async (sessionId) => (await sessionChannelsRepo.findBySessionId(sessionId))?.channel_id ?? null,
        pin: pinChannelMessage,
        unpin: unpinChannelMessage,
        resolveMentionUserId: deps.resolveMentionUserId,
        log,
      }, ev).catch((e) => log.warn(`human todo notice failed session=${ev.target_session_id}: ${(e as Error).message}`));
      return;
    }
    if (ev.type === "session.inject") {
      const src = ev.source ?? "";
      // 委託 (delegation) 由来の inject は Cc がその場で組み立てたタスク本文であり、
      // transcript には出ない。 段階注入の第 2 段階 (実装タスク) がここに来るので、
      // 転記しないと「何を委託したか」が Discord にまったく残らない。
      const delegationKind = taskKindForInjectSource(src);
      if (delegationKind) {
        if (!await isActiveDiscordSession(ev.target_session_id)) return;
        if (!await sessionOutputEnabled(ev.target_session_id, "inject_transcript")) return;
        const surface = await sessionChannelsRepo.findBySessionId(ev.target_session_id);
        if (!surface || !webhooks) return;
        const webhookPool = webhooks;
        void queueSessionTaskPost(ev.target_session_id, async () => {
          const state = await deps.readModel.getSessionRelayState(ev.target_session_id);
          await postSessionTaskBody({
            sessionId: ev.target_session_id,
            channelId: surface.channel_id,
            kind: delegationKind,
            taskText: stripDelegationInjectHeader(ev.text),
            // 第 2 段階が届いた時点で「伏せていた本文」は解禁済み。
            stagedPending: false,
            alreadyPinned: state?.taskPinned === true,
            webhooks: webhookPool,
            sessionsRepo: deps.sessionsRepo,
            pin: pinChannelMessage,
            log,
          });
        }).catch((e) => log.warn(
          `delegation inject mirror failed session=${ev.target_session_id}: ${(e as Error).message}`,
        ));
        return;
      }
      // 環境同期: 相手プラットフォーム(Slack)由来の inject を Discord の session channel
      // にも発言者付きで転記する。Discord 由来は元発言が既に表示済なので転記しない。
      // 制御 inject (/enter 等、source 例 "discord-enter") は ^slack: に一致せず除外。
      if (parseInjectSource(src).platform === "slack") {
        if (!await isActiveDiscordSession(ev.target_session_id)) return;
        const who = ev.author_label?.trim() || "Slack user";
        void (async () => {
          const client = await webhooks.getForSession(ev.target_session_id);
          if (!client) return;
          await webhooks.send(client, { content: ev.text.slice(0, 1900), username: `🔁 Slack / ${who}` });
        })().catch((e) => log.warn(`slack inject mirror failed session=${ev.target_session_id}: ${(e as Error).message}`));
        return;
      }
      // Cc 由来 inject (作業ポリシー更新 / 委託の状態通知 / auto:inquiry 等) は PTY に入る
      // だけで Discord にも transcript にも残らないので、 session thread へ転記する。
      // 転記対象の判定は ccInjectMirrorPost (spec/feature/discord-session-task-post.md §3.6)。
      // 部署の出力方針で指令の転記を切っていれば、 エラーの知らせだけを出す (総務、 departments.md §9.4)。
      if (!await isActiveDiscordSession(ev.target_session_id)) return;
      const ccPost = ccInjectMirrorPost({
        source: src,
        text: ev.text,
        injectTranscript: await sessionOutputEnabled(ev.target_session_id, "inject_transcript"),
      });
      if (!ccPost) return;
      void (async () => {
        const client = await webhooks.getForSession(ev.target_session_id);
        if (!client) return;
        await webhooks.send(client, { content: ccPost.content, username: ccPost.username });
      })().catch((e) => log.warn(`cc inject mirror failed session=${ev.target_session_id}: ${(e as Error).message}`));
    }
  }

  try {
    await gatewayLease.login();
    // 共有 Client が先に ready 済みなら ClientReady はこの runtime には再発火しない。
    // 明示的に同じ初期化へ合流し、guild ごとの layout/timer を必ず準備する。
    if (client.isReady()) {
      onClientReady(client as Client<true>);
      await readyInitialization;
    }
  } catch (error) {
    detachClientListeners();
    await Promise.all([teamDiscussionFacilitation?.stop(), teamDiscussionAnswers?.stop(), hideoutService.stop(), stopHideoutRefresh?.()]);
    stopHideoutRefresh = undefined;
    await gatewayLease.release();
    throw error;
  }
  if (gatewayClosed) throw new Error("discord gateway closed during startup");
  if (deps.teamRoleAssignments) {
    const directory = deps.teamRoleAssignments.guilds;
    const readyGuild = () => client.isReady() && !gatewayClosed && !stopping ? activeGuild : null;
    directory.set(subsidiaryId, readyGuild);
    clientListenerCleanup.push(() => {
      if (directory.get(subsidiaryId) === readyGuild) directory.delete(subsidiaryId);
    });
  }
  pushWarning?.start();
  stopArticleDelivery = articles.startDelivery(message=>log.warn(message));

  return {
    name: "discord",
    async postToSession(input) {
      if (gatewayClosed || stopping || !webhooks) return;
      const client = await webhooks.getForSession(input.sessionId);
      if (!client) return;
      await webhooks.send(client, {
        content: input.text,
        username: input.authorLabel?.trim() || "Concordia",
      });
    },
    async ensureSessionSurface(sessionId) {
      if (gatewayClosed || stopping || !activeGuild || !layout) return;
      const state = await deps.readModel.getSessionRelayState(sessionId);
      const surface = resolveForumSessionSurface(layout, state?.delegationRunId ?? null);
      const teamId = (await deps.sessionsRepo.findSession(sessionId))?.team_id ?? null;
      const runtimeTeamId = await teamOwnership.ownsNow(teamId) ? teamId : null;
      const surfaceLayout = {
        ...layout,
        sessionForumId: await resolveTeamSessionForumId(
          teamsRepo,
          runtimeTeamId,
          surface.label === "TaskWorkflow" ? "task" : "session",
          surface.label === "TaskWorkflow" ? surface.forumId : await sessionDepartmentForumId(sessionId, surface.forumId),
        ),
      };
      await onSessionRegistered(
        { guild: activeGuild, layout: surfaceLayout, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined, readWorkPhase },
        {
          sessionId,
          agentType: state?.provider ?? null,
          delegationEmoji: state?.delegationEmoji ?? null,
          roleLabel: state?.roleLabel ?? null,
          repoPath: state?.repoPath ?? null,
          branch: state?.branch ?? null,
          model: state?.model ?? null,
          effortLevel: state?.effortLevel ?? null,
          fastMode: state?.fastMode ?? null,
          currentTask: state?.currentTask ?? null,
          projectCodes: projectResolver.codesForRepos(readActiveRepos(state)),
          surfaceLabel: surface.label,
          delegationRunId: surface.delegationRunId,
        },
      );
      await upsertStatusCardForSession({
        guild: activeGuild,
        layout,
        configRepo,
        sessionChannelsRepo,
        readModel: deps.readModel,
        log,
      }, sessionId, { allowCreate: true });
      if (state) {
        const delegationRun = state.delegationRunId ? await delegationRepo.findRun(state.delegationRunId) : null;
        await updateSessionSurfaceMetadata(
          { guild: activeGuild, layout, repo: sessionChannelsRepo, log, webhooks: webhooks ?? undefined },
          {
            sessionId,
            repoPath: state.repoPath,
            branch: state.branch,
            model: state.model,
            effortLevel: state.effortLevel,
            fastMode: state.fastMode,
            statusCardChannelId: getStatusChannelId(configRepo, sessionId),
            surfaceLabel: delegationRun ? "TaskWorkflow" : "Session",
            delegationRunId: delegationRun?.id ?? null,
          },
        ).catch((e) => log.warn(`session-forum: starter update failed ${sessionId}: ${(e as Error).message}`));
      }
    },
    async postQuestion(input) {
      if (gatewayClosed || stopping || !activeGuild) return;
      await postQuestion(
        {
          guild: activeGuild,
          sessionChannelsRepo,
          pendingQuestionsRepo,
          log,
          // EventBus 経由だけでなく ChatPlatform API 経由の質問も同じチーム面へ出す。
          resolveTeamChannelId: (sessionId) => teamCardChannelForSession(sessionId, "question"),
          recordQuestionMessageId: (sessionId, messageId) =>
            recordQuestionCardMessageId(deps.sessionsRepo, sessionId, messageId, log),
        },
        { target_session_id: input.target_session_id, question_id: input.question_id, question: input.question, options: input.options },
      );
    },
    async relayFrame(input) {
      if (gatewayClosed || stopping) return;
      // D6 egress consumes canonical session.message events. Re-enter raw
      // federation frames through the projector instead of passing them to the
      // retired transcript-frame egress branch.
      eventBus.emit({
        type: "transcript.frame",
        target_session_id: input.target_session_id,
        kind: input.kind as never,
        payload: input.payload as never,
        seq: input.seq ?? 0,
        ts: Math.floor(Date.now() / 1000),
      });
    },
    async stop() {
      stopping = true;
      pushWarning?.stop();
      // 自分が登録した場合だけ外す。子会社 Bot の停止で本社の egress を落とさない。
      if (federationEgressRegistered) {
        federationEgressRegistered = false;
        deps.setFederationEgressExecutor?.(null);
      }
      if (federationMirrorRegistered) {
        federationMirrorRegistered = false;
        deps.setFederationMirrorPostOpener?.(null);
      }
      if (domainReviewPosterRegistered) {
        domainReviewPosterRegistered = false;
        deps.setDomainReviewPoster?.(null);
      }
      await stopLifecycle([
        { name: "event subscription", stop: () => { unsubscribe?.(); unsubscribe = null; } },
        { name: "runtime timers", stop: () => clearRuntimeTimers() },
        { name: "error monitor", stop: () => { errorMonitor?.stop(); errorMonitor = null; } },
        { name: "discord client listeners", stop: () => detachClientListeners() },
        { name: "discord gateway lease", stop: () => gatewayLease.release() },
      ], (message) => log.warn(message));
      deps.onRuntimeState?.({ running: false, status: "stopped" });
    },
  };
}
