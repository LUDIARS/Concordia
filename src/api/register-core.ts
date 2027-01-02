import type { Awaitable } from "../shared/awaitable.js";
import { runAvailableText } from "../rules/available-text-runner.js";
import { ConfluxService } from "../harness/reliability/conflux-service.js";
import { cloudWorkRouter } from "./cloud-work.js";
import { orbisRouter } from "./orbis.js";
import { createOrbisRuntime } from "../orbis/runtime.js";
import { createCloudBatchKicker, createCloudWorkRuntime } from "../cloud-work/runtime.js";
import { createColabRuntime, settingsColabCredentials } from "../cloud-work/colab-runtime.js";
import { createAwsRuntime } from "../cloud-work/aws-runtime.js";
import { startCloudBatchSchedule } from "../cloud-work/batch-schedule.js";
import { serviceStatusRouter } from "./service-status.js";
import { serviceStatusClient } from "../service-status/client.js";
import { choresRouter } from "./chores.js";
import { deskRouter, type DeskApiDeps } from "./desk.js";
import { ioVoiceRouter, type IoVoiceApiDeps } from "./io-voice.js";
import { controlCardsRouter, type ControlCardsApiDeps } from "./control-cards.js";
import { managementAdminRouter, managementRouter } from "./management.js";
import { autonomousLoopRouter } from "./autonomous-loop.js";
import type { CircuitBreakerService } from "../management/circuit-breaker-service.js";
import { sprintDialoguesRouter } from "./sprint-dialogues.js";
import { dailyGoalRunRouter } from "./daily-goal-run.js";
import { autoLoopRouter } from "./auto-loop.js";
import { taskflowTriageRouter } from "./taskflow-triage.js";
import { taskflowConfirmationsRouter } from "./taskflow-confirmations.js";
import type { TriageRuntime } from "../taskflow/triage-runtime.js";
import type { AutoLoopRepository } from "../auto-loop/repository.js";
import type { AutoLoopStatus } from "../auto-loop/status.js";
import type { AutoLoopEffectiveState } from "../auto-loop/effective-state.js";
import { controlSessionRouter, type ControlSessionApiDeps } from "./control-session.js";
import type { DailyGoalRunService } from "../daily-goal-run/service.js";
import { actioChatRouter, type ActioChatDeps } from "./actio-chat.js";
import type { SprintDialoguesRepository } from "../sprint-dialogues/repository.js";
import type { ChoresService } from "../chores/service.js";
import type { ManagementService } from "../management/service.js";
import type { Gen5StatusService } from "../gen5-flow/application/project-status.js";
import { gen5StatusRouter } from "./gen5-status.js";
import { harnessConfluxRouter } from "./harness-conflux.js";
import type { Hono } from "hono";
import { requestStartupPolicyRefresh, type PolicyDeps } from "./sessions/startup-policy-check.js";
import { existsSync } from "node:fs";
import { access, utimes } from "node:fs/promises";
import { resolveProjectlessConsultLaunch } from "../consultation/projectless-consult-launch.js";
import { createConsultApiRuntime } from "../consultation/api/consult-api-runtime.js";
import { registerConsultApiSession } from "../consultation/api/consult-api-session.js";
import { CONSULT_INTAKE_UNVERIFIED, consultAcceptance } from "../consultation/api/consult-api-requester.js";
import type { ConsultBudget } from "../consultation/api/consult-api-budget.js";
import { orgBudgetRefusalResponse } from "../org-budget/budget-refusal.js";
import { CONSULT_API_OPENAI_DISABLED, explicitConsultApiTarget, resolveConsultApiTarget } from "../consultation/api/consult-api-model.js";
import { consultOpenAiEnabledFromEnv } from "../consultation/api/consult-api-config.js";
import type { ConsultIntakeVouchersRepo, ConsultRequesterBlocksRepo } from "../db/consult-intake-repo.js";
import { consultBlocksRouter } from "./consult-blocks.js";
import { separateAccountKeyPresence } from "../rules/separate-account-key.js";
import { SEPARATE_ACCOUNT_UNCONFIGURED } from "../rules/separate-account-auth.js";
import {
  duplicateShortcutBlock,
  findDuplicateCandidates,
  type PublishedConsultation,
} from "../consultation/duplicate-consultation.js";

/** 重複の候補として見る公開済みの相談の件数 (新しい順)。 */
const PUBLISHED_CONSULTATION_SCAN_LIMIT = 500;
import { parseDepartmentSettings } from "../departments/settings.js";
import { randomUUID } from "node:crypto";
import { dirname, join, resolve } from "node:path";
import { reportError } from "../errors.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { TasksRepo } from "../db/tasks-repo.js";
import type { ChatRepo } from "../db/chat-repo.js";
import type { ConcordiaConfig } from "../shared/config.js";
import { sessionsRouter } from "./sessions.js";
import { reportsRouter } from "./reports.js";
import { sessionLogsRouter } from "./session-logs.js";
import { setupRouter } from "./setup.js";
import { skillsRouter } from "./skills.js";
import { SkillCatalogStore } from "../skills/catalog-store.js";
import { rulesRouter, serialize as serializeRule } from "./rules.js";
import { subsidiaryPatrolRouter } from "./subsidiary-patrol.js";
import { parseSubsidiaryDefaults } from "../rules/patrol-config.js";
import type { SubsidiaryPatrolDefaultsRepo } from "../db/subsidiary-patrol-defaults-repo.js";
import { libraryRouter } from "./library.js";
import { processesRouter } from "./processes.js";
import { statRouter } from "./stat.js";
import { workRouter } from "./work.js";
import { prsRouter, type PrsApiDeps } from "./prs.js";
import { confirmRouter } from "./confirm.js";
import type { ConfirmService } from "../release/confirm-service.js";
import type { ProcessManager } from "../processes/manager.js";
import type { ProcessesRepo } from "../db/processes-repo.js";
import type { SkillsRepo } from "../db/skills-repo.js";
import type { RulesRepo } from "../db/rules-repo.js";
import type { RuleVersionsRepo } from "../db/rule-versions-repo.js";
import type { PatrolApiDeps } from "./rules-patrol.js";
import type { StatsRepo } from "../db/stats-repo.js";
import type { PrRecordsRepo } from "../db/pr-records-repo.js";
import type { SessionTaskRecordsRepo } from "../db/session-task-records-repo.js";
import type { TranscriptLogsRepo } from "../db/transcript-logs-repo.js";
import type { SessionMessagesRepo } from "../db/session-messages-repo.js";
import type { SessionMessageReadsRepo } from "../db/session-message-reads-repo.js";
import { eventBus, type ConcordiaEvent } from "../events.js";
import type { WebPushRepo } from "../db/web-push-repo.js";
import type { WebPushService } from "../push/service.js";
import { pushRouter } from "./push.js";
import type {
  DiscordPendingQuestionsRepo,
  DiscordSessionChannelsRepo,
  DiscordConfigRepo,
} from "../db/discord-repo.js";
import type { AdminState } from "../admin/state.js";
import type { CostBudgetStatus } from "../cost/usage-tracker.js";
import type { SecretBox } from "../shared/secret-box.js";
import type { SlackConfigRepo } from "../db/slack-config-repo.js";
import { settingsRouter } from "./settings.js";
import { adminActorGuard } from "./admin-actor-guard.js";
import { requireAdminForAutoLoopWrites } from "./auto-loop-write-guard.js";
import { orgBudgetsRouter } from "./org-budgets.js";
import type { OrgBudgetAdmin } from "../org-budget/org-budget-admin.js";
import { ownerTicketsRouter } from "./owner-tickets.js";
import type { OwnerTicketService } from "../personal-contract/owner-ticket-service.js";
import { launchProposalsRouter } from "./launch-proposals.js";
import type { LaunchProposalsService } from "../launch-proposals/service.js";
import { ownerDeviceKeysRouter } from "./owner-device-keys.js";
import { ownerEntryRouter } from "./owner-entry.js";
import { remoteOwnerEntryRouter } from "./remote-owner-entry.js";
import type { OwnerDeviceKeysService } from "../owner-widget-entry/device-key-service.js";
import type { OwnerEntryReceiptsStore } from "../owner-widget-entry/receipts-repo.js";
import { OWNER_WIDGET_INJECT_SOURCE } from "../personal-contract/inject-origin.js";
import { WIDGET_CALLER_TOKEN_HEADER } from "../shared/widget-caller-token.js";
import { launchRefusalResponse, requestLaunchOrigin } from "./launch-origin-request.js";
import { MODEL_TIERS, type ModelTier } from "../delegation/model-tier-policy.js";
import { personalContractLaunchRefusal, type LaunchOrigin } from "../personal-contract/launch-origin.js";
import { githubRouter, type GithubRouterDeps } from "./github.js";
import { enqueueGlabSpecDraft } from "../glab-unity-hub/adapters/module-store.js";
import { githubAdminRouter, type GithubAdminRouterDeps } from "./github-admin.js";
import { lineWebhookAdminRouter } from "../line-webhook/admin-route.js";
import { readLineWebhookTargets } from "../line-webhook/targets.js";
import { MemoryLineTalkLinkStore, type LineTalkLinkStore } from "../line-webhook/talk-links.js";

const LINE_WEBHOOK_TARGETS_KEY = "services.line_webhook_targets";
import { discordChatRelayAdminRouter } from "../discord-chat-relay/admin-route.js";
import { DISCORD_CHAT_RELAY_TARGETS_KEY } from "../discord-chat-relay/runtime.js";
import { readDiscordChatRelayTargets } from "../discord-chat-relay/targets.js";
import type { GithubConfigRepo } from "../db/github-config-repo.js";
import {
  createSettingsDbReader,
  createSettingsDbWriter,
} from "../config/settings/db-bindings.js";
import type { ChannelDirectory } from "./sessions/deps.js";
import { federationRouter, type FederationApiDeps } from "./federation.js";
import { spawnRouter } from "./spawn.js";
import { machinesRouter } from "./machines.js";
import type { ProjectCreatedEvent } from "../deploy/project-created.js";
import { projectCodesRouter } from "./project-codes.js";
import { serviceVersionsRouter } from "./service-versions.js";
import { serviceDeployedRouter } from "./service-deployed.js";
import { releasePublishedRouter } from "./release-published.js";
import { playtestReviewRouter } from "./playtest-review.js";
import { packageUpdatesRouter } from "./package-updates.js";
import type { PackageUpdateLedger } from "../deploy/package-updates.js";
import { aiNotesRouter } from "./ai-notes.js";
import type { PublicationService } from "../ai-notes/publication-service.js";
import type { DeploymentDelivery, DeploymentLedger, DeploymentLookup } from "../deploy/service-deployed.js";
import type { ReleaseNoticeDelivery, ReleaseNoticeLedger, ReleaseNoticeLookup } from "../deploy/release-published.js";
import { sessionPushCheckRouter } from "./session-push-check.js";
import { selectProjectStartupWorkflow } from "../control/project-startup-workflow.js";
import { domainReviewRouter, type DomainReviewApiDeps } from "./domain-review.js";
import { normalizeRepoOrigin } from "../pr/normalize.js";
import { delegationRouter } from "./delegation.js";
import { delegationSidecarRouter } from "./delegation-sidecar.js";
import { createRuleBasedSidecarClassifier } from "../delegation/sidecar/classifier.js";
import type { SidecarRouteClassifier } from "../delegation/sidecar/route-policy.js";
import type { SidecarRecordsRepo } from "../delegation/sidecar/records-repo.js";
import type { ConversationService } from "../control/conversation/service.js";
import type { ConversationRepo } from "../control/conversation/repo.js";
import { readSubsidiaryId } from "../shared/subsidiary-id.js";
import type { DelegationMemoriaPort } from "../delegation/memoria-task.js";
import type { MemoriaClient, MemoriaTask } from "../memoria/client.js";
import { parseRuntimeOptions, type DelegationRepo } from "../db/delegation-repo.js";
import type { DelegationService } from "../delegation/service.js";
import { canonicalTemplateCallName } from "../delegation/template-call-names.js";
import type { DelegationQueue } from "../delegation/queue.js";
import { refreshDelegationIdentifierTemplates } from "../delegation/seed.js";
import { forumLaunchProvider, forumSessionHostAccess } from "../delegation/forum-session-launch.js";
import { substituteVars } from "../delegation/service.js";
import {
  forgetPendingDelegationSpawnBySpawnId,
  recordPendingDelegationSpawn,
} from "../control/pending-delegation-spawns.js";
import { resolveDepartmentLaunch } from "../departments/launch-resolution.js";
import { applySpawnLaunch, readSpawnLaunchRequest } from "../departments/spawn-request.js";
import { audienceGuidanceBlock } from "../dialogue/audience-guidance.js";
import { buildLaunchContext } from "../dialogue/launch-context.js";
import { isOutputEnabled, resolveSessionOutputMode } from "../departments/output-policy.js";
import { useCasesRouter, sessionCorrectionsRouter } from "./use-cases.js";
import { requesterProfilesRouter } from "./requester-profiles.js";
import type { UseCasesRepo } from "../db/use-cases-repo.js";
import type { UseCaseCorrectionsRepo } from "../db/use-case-corrections-repo.js";
import type { RequesterProfilesRepo } from "../db/requester-profiles-repo.js";
import type { ConsultationIntakesRepo } from "../db/consultation-intakes-repo.js";
import { readConsultIntakeRequest } from "../dialogue/intake-request.js";
import type { PublicationService as ConsultationPublicationService } from "../consultation/publication-service.js";
import type { DriveTransferService } from "../consultation/drive-transfer-service.js";
import { consultationsRouter } from "./consultations.js";
import { consultationDriveRouter } from "./consultation-drive.js";
import type { BountyIntakeService } from "../bounty/intake-service.js";
import { mountBountyRoutes, type BountyFlowRoutesDeps } from "./bounty-routes.js";
import type { BountyOperatorVerifier } from "./bounty-actor.js";
import type { OpenBountyEventNotice } from "../shared/bounty-event-notice.js";
import { isProjectlessConsultDepartment } from "../consultation/projectless-consult.js";
import type { DepartmentRow } from "../db/departments-repo.js";
import type { PrivateChannelsRepo } from "../db/private-channels-repo.js";
import { privateChannelsRouter } from "./private-channels.js";
import { testForumAdminRouter } from "./test-forum-admin.js";
import type { UseCaseService } from "../dialogue/use-case-service.js";
import { modelCatalogRouter } from "./model-catalog.js";
import type { ModelRoleRepo } from "../db/model-role-repo.js";
import { buildRoleMap } from "../model-catalog/role-map.js";
import { resolveTemplateModel } from "../model-catalog/template-model-role.js";
import type { ResidentSidecarPorts } from "../delegation/sidecar/resident-service.js";
import { ASTRA_WITH_SIDECAR_PROFILE } from "../delegation/sidecar/profile.js";
import { subsidiaryRouter } from "./subsidiary.js";
import type { SubsidiaryDiscordReader } from "../subsidiary/discord-read.js";
import { createChildLogger } from "../shared/logger.js";
import { harnessRulesRouter } from "./harness-rules.js";
import { staffRouter } from "./staff.js";
import { powerShellAuditRouter } from "./powershell-audit.js";
import { relayHealthRouter, type RelayHealthApiDeps } from "./relay-health.js";
import { privacyRouter } from "./privacy.js";
import { harnessSessionRouter } from "./harness-session.js";
import { TaskBranchService } from "../harness/reliability/task-branch-service.js";
import { nextRootCommandDrift, readRootCommandDrift, ROOT_COMMAND_DRIFT_KEY } from "../harness/reliability/root-command-drift.js";
import { submittedPrStateReader } from "../harness/reliability/task-branch-merge-state.js";
import { harnessReliabilityRouter } from "./harness-reliability.js";
import { inspectImplementationRepo } from "../implementation-tools/repo-context.js";
import { injectManualsRouter } from "./inject-manuals.js";
import { injectSourcesRouter } from "./inject-sources.js";
import type { MajorInjectEditor } from "../control/major-inject-editor.js";
import type { InjectManualsRepo } from "../db/inject-manuals-repo.js";
import { testingRouter } from "./testing.js";
import { checkoutsRouter } from "./checkouts.js";
import type { HarnessAuditRepo } from "../db/harness-audit-repo.js";
import type { HarnessBlackboxService } from "../harness/blackbox-engine.js";
import type { RunClaudeFn } from "../rules/claude-runner.js";
import { createHaikuPromptTitleSummarizer } from "./sessions/prompt-title-summarizer.js";
import type { SubsidiaryRepo } from "../db/subsidiary-repo.js";
import type { HarnessRulesRepo } from "../db/harness-rules-repo.js";
import type { StaffRepo } from "../db/staff-repo.js";
import type {
  RevisorLocalPrCloser,
  RevisorLocalPrReader,
} from "../pr/revisor-client.js";
import type { RevisorRepositoryAdmin } from "../pr/revisor-repository-client.js";
import type { RevisorConfigRepo } from "../db/revisor-config-repo.js";
import { revisorAdminRouter } from "./revisor-admin.js";
import type { SubsidiaryBotManager } from "../subsidiary/manager.js";
import type { ModelCatalogRepo } from "../db/model-catalog-repo.js";
import {
  isSpawnProvider,
  isInteractiveSpawnPlatformSupported,
  resolveAgentHomeCwd,
  resolveCastraDefaultCwd,
  resolveSpawnCwd,
  spawnSession,
  SPAWN_PROVIDERS,
  type SpawnRequest,
  type SpawnResult,
  type SpawnMode,
} from "../control/spawner.js";
import { prepareSpawnTarget } from "../control/spawn-target.js";
import { rebaseSeedCwd } from "../control/seed-cwd-rebase.js";
import { interactiveSpawnEnvironment } from "../control/interactive-spawn-env.js";
import { resolveTeamSpawnCwd } from "../control/team-spawn-cwd.js";
import {
  goalAndGoEnabled,
  resolveEffectiveDelegationRuntimeOptions,
  resolveDelegationRuntimeArgs,
  resolveDelegationRuntimeEnv,
  resolveDelegationSpawn,
  GEMMA4_12_DEFAULT_MODEL,
} from "../control/provider-preset.js";
import { reapOrphans } from "../control/reaper.js";
import type { ControlJobsRepo } from "../db/control-jobs-repo.js";
import { runWsCleanup } from "../control/ws-cleanup.js";
import { stopWrappedSession, type WrappedSessionStopDeps } from "../control/wrapped-session-stop.js";
import { startDetachedBackendRestart } from "../control/backend-restart.js";
import type { TaskStore } from "../taskflow/store.js";
import type { TaskflowStateStore } from "../taskflow/state-store.js";
import { taskflowRouter } from "./taskflow.js";
import { knowledgeFlowTasksRouter } from "./knowledge-flow-tasks.js";
import { KNOWLEDGE_STAGE_ABANDONED_ERROR, knowledgeFlowRunsRouter } from "./knowledge-flow-runs.js";
import { readStartedMarker } from "../delegation/tendentia-grok/started-marker.js";
import { stopCompletedSessionProcesses } from "../control/session-end-process.js";
import { tasksRouter } from "./tasks.js";
import { readSpawnEmoji } from "./spawn-emoji.js";
import type { CcTaskRepository } from "../fallback-tasks/repository.js";
import type { DelegationRunRow } from "../db/delegation-repo.js";
import { mountRouteGroups } from "./route-groups.js";
import { CRON_JOBS, type CronJobDefinition } from "../scheduler/cron-jobs.js";
import { registerCronJobAgentRoutes, serializeCronJobAgent } from "./cron-job-agent-routes.js";
import { inquiryRouter } from "./inquiry.js";
import { pendingQuestionProbe } from "../control/pending-question-blocker.js";
import { directorRouter } from "./director.js";
import type { DirectorService } from "../director/service.js";
import { implementationToolsRouter } from "./implementation-tools.js";
import { developerToolsRouter } from "./developer-tools.js";
import type { DeveloperToolsService } from "../developer-tools/service.js";
import type { ImplementationToolsService } from "../implementation-tools/service.js";
import { workflowGate } from "../workflow/api-gate.js";
import { isContractComplete, parseContractMetadata } from "../contract/schema.js";
import { inquirySubjectFromTriggeredBy } from "../harness/inquiry-readonly.js";
import { concordiaBaseUrl } from "../config/service-urls.js";
import { createConsultationSafety } from "../consultation/safety-runtime.js";
import { consultationSafetyRouter } from "./consultation-safety.js";
import { WORKFLOW_KEYS, isWorkflowKey } from "../workflow/keys.js";
import { teamsRouter, parseTeamSettings } from "./teams.js";
import { teamRoleAssignmentRouter } from "./team-role-assignment.js";
import type { AssignTeamRole } from "../team-role-assignments/assign.js";
import type { AssignTeamRoleByTag } from "../team-role-assignments/assign-by-tag.js";
import { teamDiscussionAttachmentsRouter, type TeamDiscussionAttachmentsDeps } from "./team-discussion-attachments.js";
import type { TeamsRepo } from "../db/teams-repo.js";
import { departmentsRouter } from "./departments.js";
import type { DepartmentsRepo } from "../db/departments-repo.js";
import type { DepartmentService } from "../departments/service.js";
import type { TeamMetricsRepo } from "../db/team-metrics-repo.js";
import type { ProjectCodesRepo } from "../db/project-codes-repo.js";
import type { EscalationRepo } from "../db/escalation-repo.js";
import { wsReceivers } from "./ws-receivers.js";

const restartLog = createChildLogger("api/backend-restart");
const spawnMemoriaLog = createChildLogger("api/spawn-memoria");
const glabSpecLog = createChildLogger("api/glab-spec-draft");
const inquiryLog = createChildLogger("api/inquiry-context");
const delegationSettingsLog = createChildLogger("api/delegation-settings");
const consultGuidanceLog = createChildLogger("api/consult-role-guidance");
const consultApiLog = createChildLogger("api/consult-api");

export interface CoreSessionDeps {
  repo: SessionsRepo;
  controlJobs: ControlJobsRepo;
  tasks: TasksRepo;
  escalations: EscalationRepo;
  chat: ChatRepo;
  skills: SkillsRepo;
  /** Castra / user 領域のスキル一覧 (設計 §10.2 C-8)。 未注入なら自前で作る。 */
  skillCatalog?: SkillCatalogStore;
  rules: RulesRepo;
  /** rule 設定の版履歴 (spec/feature/patrol-chat.md §8)。 */
  ruleVersions?: RuleVersionsRepo;
  /** 巡回チャットの子会社ごとの既定値。 */
  subsidiaryPatrolDefaults?: SubsidiaryPatrolDefaultsRepo;
  /** 巡回チャットの台帳と素材元。 未配線なら巡回 rule は作れない。 */
  patrolApi?: PatrolApiDeps;
  processes: ProcessesRepo;
  stats: StatsRepo;
  prs: PrRecordsRepo;
  sessionTaskRecords: SessionTaskRecordsRepo;
  transcriptLogs: TranscriptLogsRepo;
  pendingQuestions: DiscordPendingQuestionsRepo;
  discordChannels: DiscordSessionChannelsRepo;
  discordConfig: DiscordConfigRepo;
  channelDirectory: ChannelDirectory;
  sessionMessages: SessionMessagesRepo;
  sessionMessageReads: SessionMessageReadsRepo;
  /** Lifecycle-owned projector used when a transcript frame is intentionally not emitted. */
  projectSessionEvent: (event: ConcordiaEvent) => void | Promise<void>;
  webPush: WebPushRepo;
  webPushService: WebPushService;
  /** relictor / handover のユースケース (自動引き継ぎ監視と共有)。 */
  succession?: import("../control/succession/session-succession-service.js").SessionSuccessionService;
  /** リポ担当エージェント (spec/feature/session-auto-succession.md §3)。 */
  repoAgents?: import("../control/succession/repo-agent-service.js").RepoAgentService;
}

export interface CoreDelegationDeps {
  delegation: DelegationRepo;
  delegationService: DelegationService;
  /** Astra With Sidecar の記録。 未注入なら Sidecar の起動制限と /v1/delegation/sidecar は生えない。 */
  sidecarRecords?: SidecarRecordsRepo;
  /** 振り分け分類器。未指定なら規則ベース既定、null なら分類器なし (親保持)。 */
  sidecarClassifier?: SidecarRouteClassifier | null;
  /** 論理会話と実行セッション交代 (Astra With Sidecar)。 */
  conversations?: { service: ConversationService; repo: ConversationRepo };
  teams?: TeamsRepo;
  assignTeamRole?: AssignTeamRole;
  assignTeamRoleByTag?: AssignTeamRoleByTag;
  /** 部署 (spec/feature/departments.md)。 未注入なら /v1/departments は生えず、 起動の department 指定は 503。 */
  departments?: DepartmentsRepo;
  departmentService?: DepartmentService;
  /** 対話の前提データ (spec/feature/dialogue-context.md)。 揃っていなければ関連 API は生えない。 */
  useCases?: UseCasesRepo;
  useCaseService?: UseCaseService;
  useCaseCorrections?: UseCaseCorrectionsRepo;
  requesterProfiles?: RequesterProfilesRepo;
  /** 事前ヒアリングの記録 (spec/feature/tech-consultation.md §3)。 未注入なら記録だけを省く。 */
  consultationIntakes?: ConsultationIntakesRepo;
  /**
   * プロジェクトを持たない相談部署の作業ディレクトリの置き場所 (spec/feature/tech-consultation.md §6)。
   * 既定は E:/Document/Consult (役職ごとのフォルダと相談専用の Claude 設定フォルダ)。 未注入ならその起動は 503。
   */
  consultWorkspaceRoot?: string;
  /**
   * 本社の相談の開始時に添える社内資料の地図 (Notion 記事マップ。 spec/feature/tech-consultation.md §6.5)。
   * 未注入なら添えない。 子会社の相談では呼ばない。
   */
  consultKnowledgeContext?: () => Promise<string | null>;
  /**
   * API で動かす相談の差し替え口 (テスト用): fetch・相談部屋への結び付けを待つ上限・env・transcript を残す日数 (既定 7)。
   */
  consultApi?: {
    fetcher?: typeof fetch;
    relayWaitMs?: number;
    env?: Readonly<Record<string, string | undefined>>;
    transcriptRetentionDays?: number;
    /** 相談の情報保護の判定の分類器 (テスト用。 既定は safety-runtime.ts の分類器)。 */
    safetyClassify?: (prompt: string) => Promise<string>;
  };
  /**
   * 組織キー予算の口 (spec/feature/org-key-budget.md §6)。 相談 API の起動前の判定と、 呼び出しごとの予約・精算に使う。
   * 未注入なら相談 API は起動しない (fail-closed。 bootstrap/org-budget-runtime.ts が作る)。
   */
  orgBudget?: ConsultBudget | null;
  /** プライベート相談の公開候補 (spec/feature/tech-consultation.md §5)。 未注入なら /v1/consultations は生えない。 */
  consultationPublications?: ConsultationPublicationService;
  /** 相談のファイル受け渡し (spec/feature/tech-consultation.md §6.4)。 未注入なら /v1/consultations/:id/drive は生えない。 */
  consultationDrive?: DriveTransferService;
  /** 削除済み相談チャンネルの復元 API が相談を引くのに使う。 */
  privateConsultations?: Pick<import("../db/private-consultations-repo.js").PrivateConsultationsRepo, "find">;
  /** バグ報告の受付 (spec/feature/bug-bounty.md §3)。 未注入なら /v1/bounty は生えない。 */
  bountyIntake?: BountyIntakeService;
  /** 操作者の経路の鍵の検証 (CC-BOUNTY-INV-10)。 */
  bountyOperator?: BountyOperatorVerifier;
  /** 仕分け・再審・修正・反映確認・管理面・公開面 (bug-bounty.md §5-§8.2)。 */
  bountyFlow?: BountyFlowRoutesDeps;
  /** 開催中のバウンティ企画 (クラシファイアと起動案内の併記、bug-bounty.md §18.5)。 未注入なら企画なし。 */
  openBountyEvents?: () => Awaitable<OpenBountyEventNotice[]>;
  /** 公開済みの相談 (重複した相談の近道の候補、 tech-consultation.md §6)。 */
  publishedConsultations?: { listPublished(limit: number): Awaitable<PublishedConsultation[]> };
  /** 報告用のプライベートチャンネル (spec/feature/private-channels.md)。 未注入なら API は生えない。 */
  privateChannels?: PrivateChannelsRepo;
  projectCodes: ProjectCodesRepo;
  /** ドメインレビュー投稿の発火口 (未注入ならルート自体を生やさない)。 */
  domainReview?: DomainReviewApiDeps;
  /** チームカードのメトリクス read model。 未注入なら GET /v1/teams は metrics 無しで返す。 */
  teamMetrics?: TeamMetricsRepo;
  /** 確認フロー (develop → 確認 → main)。 未注入なら /v1/confirm は生えない。 */
  confirmService?: ConfirmService;
  /** delegation 実行キュー (同時実行上限 + 待ち行列)。 未注入なら /v1/delegation/queue は 503。 */
  delegationQueue?: DelegationQueue;
  modelCatalog: ModelCatalogRepo;
  modelRoles?: ModelRoleRepo;
  /** role map ファイルを書き直す (src/model-catalog/role-map-file.ts)。 */
  onRoleMapChanged?: () => void;
  residentSidecars?: ResidentSidecarPorts;
  testingClaims?: import("../db/testing-claims-repo.js").TestingClaimsRepo;
  subsidiary?: SubsidiaryRepo;
  harnessRules?: HarnessRulesRepo;
  /** 社員名簿 (役職権限登録リスト)。 未注入なら /v1/staff は生えない。 */
  staff?: StaffRepo;
  /** 持ち主の判定器 (env だけから作る)。 未注入ならマージ・クローズ API は 503。 */
  inputAuthority?: import("../staff/owner-principal.js").InputAuthorityResolver;
  /** PowerShell 実行の監査ログ。 未注入なら /v1/powershell は生えない (読み取りだけ)。 */
  powerShellAudit?: Pick<import("../db/powershell-audit.js").PowerShellAudit, "list">;
  /** Discord 配達の停止判定 (読み取りだけ)。 未注入なら /v1/discord/relay-health は生えない。 */
  relayHealth?: RelayHealthApiDeps;
  /** 人単位の個人データの書き出し・削除 (spec/data/log-retention.md §4)。未注入なら /v1/privacy は生えない。 */
  personalData?: Omit<import("./privacy.js").PrivacyApiDeps, "authorize">;
  /** Revisor local PR の読み取り口。 未注入なら /v1/prs/revisor は configured=false。 */
  revisorLocalPrs?: RevisorLocalPrReader;
  /** Revisor へのサービス版照会。 未注入なら /v1/service-versions は 503。 */
  revisorServiceVersions?: import("../service-versions/revisor-versions-client.js").ServiceVersionReader;
  /** project registry (Rv モード表示/変更) 用の Revisor repository 管理口。 */
  revisorAdmin?: RevisorRepositoryAdmin;
  /** Revisor workflow token の設定ストア。 未注入なら /v1/admin/revisor は生えない。 */
  revisorConfig?: RevisorConfigRepo;
  /** session の作業ブランチを Revisor へ local PR として提出する (レビュー発火)。 */
  submitLocalPr?: PrsApiDeps["submitLocalPr"];
  /** Revisor local PR を、session の直近人間指示者の権限でマージする。 */
  revisorLocalPrMerger?: PrsApiDeps["revisorMerger"];
  /** Revisor local PR を、session の直近人間指示者の権限で取り下げる。 */
  revisorLocalPrCloser?: RevisorLocalPrCloser;
  /** queued local PR を active session の明示指示で fast lane へ移す。 */
  revisorLocalPrPromoter?: PrsApiDeps["revisorPromoter"];
  /** repo_path + branch 直指定の direct 提出 (session 非依存)。 */
  submitDirectLocalPr?: PrsApiDeps["submitDirectLocalPr"];
  /** Batched implementation fast paths. Normal conversation sessions do not use them. */
  implementationTools?: ImplementationToolsService;
  developerTools?: DeveloperToolsService;
  /** kind 別 Inject マニュアル。 未注入なら /v1/admin/inject-manuals は生えない。 */
  injectManuals?: InjectManualsRepo;
  majorInjectEditor?: MajorInjectEditor;
  resolveContextLinks?: PolicyDeps["resolveContextLinks"];
  isPrivateConsultation?: (sessionId: string) => Awaitable<boolean>;
  syncInstructionFragments?: import("./sessions/deps.js").SessionsApiDeps["syncInstructionFragments"];
  harnessAudit?: HarnessAuditRepo;
  harnessRunClaude?: RunClaudeFn;
  harnessBlackbox?: HarnessBlackboxService;
  subsidiaryManager?: SubsidiaryBotManager;
  /** 子会社 Discord の読み取り (REST)。 未注入なら /discord/* は 503。 */
  subsidiaryDiscordRead?: SubsidiaryDiscordReader;
  /** セクションチャンネルの添付の取り直し (discord-notion-sync 用)。 未注入なら経路ごと出さない。 */
  teamDiscussionAttachments?: TeamDiscussionAttachmentsDeps;
  /**
   * 実装委託の追跡タスクを起票する Memoria の口。 未注入なら追跡タスク無しで委託を配る
   * (実装は止めない)。 spec/feature/delegation-implementation-inject.md。
   * `/spawn` の `memoria_task_id` 解決と正常終了時の完了にも使う。
   * `getTask` は実クライアントだけが持つので optional (テスト用の細いポートを壊さない)。
   */
  memoria?: DelegationMemoriaPort & Partial<Pick<MemoriaClient, "getTask" | "completeTask">>;
}

export interface CoreRuntimeDeps {
  actioChat?: ActioChatDeps;
  sprintDialogues?: SprintDialoguesRepository;
  /** デイリーゴール自走 (spec/feature/daily-goal-run.md)。 */
  dailyGoals?: DailyGoalRunService;
  autoLoop?: { repository: AutoLoopRepository; status: AutoLoopStatus; effective: () => Promise<AutoLoopEffectiveState> };
  taskflowTriage?: TriageRuntime;
  /** 管制セッション (spec/feature/control-session.md)。 */
  controlSession?: ControlSessionApiDeps;
  chores?: ChoresService;
  /** 依頼窓口 (Cc v5、spec/feature/request-desk.md)。 */
  desk?: DeskApiDeps;
  ioVoice?: IoVoiceApiDeps;
  /** 管制カードとスプリント状況 (Cc v5、spec/feature/control-cards.md)。 */
  controlCards?: ControlCardsApiDeps;
  /** CDGD マネジメント層 (spec/feature/cdgd-management.md)。 */
  management?: ManagementService;
  /** Gen5 の流れの状態 (spec/feature/gen5-flow-status.md)。 */
  gen5Status?: Pick<Gen5StatusService, "projectStatus">;
  autonomousLoopBreaker?: CircuitBreakerService;
  adminState: AdminState;
  /** LINE の共用チャネルのトークごとの紐付け (spec/feature/line-webhook-relay.md)。 未注入ならメモリ。 */
  lineTalkLinks?: LineTalkLinkStore;
  costStatus?: () => Promise<CostBudgetStatus>;
  processManager: ProcessManager;
  config: ConcordiaConfig;
  sweeperRunOnce: () => Promise<void>;
  toolPath: string;
  publicUrl: string;
  secretBox?: SecretBox;
  /**
   * 設定の更新と社員名簿の更新に要求する管理トークン (src/admin/admin-actor.ts)。
   * 起動時に env から取り出して渡す。 未設定 (null / 省略) なら更新は全て断る (fail-closed)。
   */
  adminActorToken?: string | null;
  /**
   * 本人のリモート MCP (Duet / dots 等) が付けるトークン (src/shared/remote-caller-token.ts)。
   * セッションの起動 (`/v1/admin/spawn-session`) とリモート MCP 入口 (`/v1/remote-owner-entry/*`) で見る。未設定なら受けない。
   */
  remoteCallerToken?: string | null;
  /**
   * Tendentia の collector が付けるトークン (src/shared/tendentia-caller-token.ts)。
   * Tendentia の Grok 委託の起動と、その run の開始時刻・終了の口でだけ見る。未設定なら受けない。
   */
  tendentiaCallerToken?: string | null;
  /**
   * 本人の iPhone ウィジェットブリッジが付けるトークン (src/shared/widget-caller-token.ts)。
   * `/v1/owner-entry/*` と `source="owner-widget"` の inject でだけ見る。未設定なら受けない。
   */
  widgetCallerToken?: string | null;
  /**
   * 本人の端末印トークン (src/shared/owner-stamp-token.ts)。
   * 直接端末セッションの登録 (`POST /v1/sessions`) で `x-concordia-owner-stamp` を検証する。未設定なら受けない。
   */
  ownerStampToken?: string | null;
  /** 端末の鍵管理 (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。 */
  ownerDeviceKeys?: OwnerDeviceKeysService;
  /** 本人の入口 POST べき等記録 (owner_entry_receipts)。 */
  ownerEntryReceipts?: OwnerEntryReceiptsStore;
  /** 組織キー予算の持ち主の口 (spec/feature/org-key-budget.md §7.1)。 未注入なら /v1/admin/budgets は生えない。 */
  orgBudgetAdmin?: OrgBudgetAdmin;
  /** 本人の券 (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。 読み取り専用監査 API とセッション登録連携に使う。 */
  ownerTickets?: OwnerTicketService;
  /** 起動の提案 (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。 実装カードの API とセッション紐付けに使う。 */
  launchProposals?: LaunchProposalsService;
  /** 会社 ID ごとの、 組織キーで動いているセッションの数 (予算の画面の同時セッション。 D8)。 */
  orgKeyActiveSessions?: () => Promise<ReadonlyMap<string, number>>;
  /**
   * 止めた依頼者の印 (spec/feature/org-key-budget.md §10.2)。 組織キー予算の管制の HMAC の鍵で引く。 鍵が無い repo なら
   * 止める操作は 503 で、 印が 1 つでもあれば依頼者を止める (fail-closed)。 未注入なら管理の API は 503、 相談 API は止めない。
   */
  consultBlocks?: ConsultRequesterBlocksRepo | null;
  /** 受付の控え (consult_intake_vouchers、 Cc の DB の口)。 未注入なら相談 API の起動は 503。 */
  consultIntakeVouchers?: ConsultIntakeVouchersRepo | null;
  /**
   * 内部トークン (src/shared/internal-actor-token.ts)。Bot の adapter の要求だけが行為者
   * (requester_*_user_id・actor_user_id・answerer・discord:/slack: の出所) を名乗れる。未設定なら行為者を受けない。
   */
  internalActorToken?: string | null;
  /** 設定レジストリが Slack 設定を読み書きするために使う。 未注入なら Slack 設定は env / 既定のみ。 */
  slackConfig?: SlackConfigRepo;
  taskStore: TaskStore;
  /** taskflow runtime state の書き込み口 (PATCH /v1/taskflow/tasks/state)。 */
  taskflowState: TaskflowStateStore;
  /** Actio 不在時にも失わない Cc 内蔵 Task と同期 outbox。 */
  fallbackTasks: CcTaskRepository;
  onTaskflowCompleted: (run: DelegationRunRow) => Promise<void>;
  syncDiscordForumTags?: (templates: Awaited<ReturnType<DelegationRepo["listTemplates"]>>) => Promise<{ forum_id: string; tags: string[] }>;
  /** Direct interactive session launcher. Tests inject a host-independent stub. */
  sessionSpawn?: (request: SpawnRequest) => SpawnResult | Promise<SpawnResult>;
  /** Optional directory for the spawn endpoint token. */
  spawnTokenCwd?: string;
  /** マルチ拠点連合の管理 API。未注入なら /v1/federation は生えない。 */
  federation?: FederationApiDeps;
  /** 原稿フローの工程・判断監査。未注入なら /v1/director は生えない。 */
  director?: DirectorService;
  /** Excubitor の service.deployed を受理する adapter 群。未注入なら受信面を公開しない。 */
  serviceDeployed?: { ledger: DeploymentLedger; lookup: DeploymentLookup; delivery: DeploymentDelivery; authorize: (header: string | undefined) => boolean };
  /** Revisor の release-published を受理する adapter 群。 */
  releasePublished?: { ledger: ReleaseNoticeLedger; lookup: ReleaseNoticeLookup; delivery: ReleaseNoticeDelivery; authorize: (header: string | undefined) => boolean };
  /** Ingenium の AI プレイテスト感想を本社の Discord / Slack へ投稿する (spec/feature/playtest-review-notify.md)。 */
  playtestReview?: Parameters<typeof playtestReviewRouter>[0];
  /** Excubitor (ergo-watch) のパッケージ更新お知らせを受理する adapter 群。 */
  packageUpdates?: { ledger: PackageUpdateLedger; configured: () => boolean; post: (content: string) => Promise<void>; authorize: (header: string | undefined) => boolean };
  /** 新規プロジェクトの本社通知 (登録で控え、初回 push で 1 回だけ送る)。 */
  projectNotice?: { arm: (event: ProjectCreatedEvent) => Promise<void>; notifyPushed: (repository: string) => Promise<void> };
  aiNotePublication?: PublicationService;
  /**
   * GitHub Issue ワークフロー。 未注入なら /v1/github と /v1/admin/github は生えない
   * (webhook の受け口ごと存在しない = 外に穴が開かない)。
   * @implements spec/feature/github-issue-workflow.md — 操作面
   */
  githubIssueWorkflow?: GithubIssueWorkflowApiDeps;
  /** Owns the cloud batch timer so backend shutdown can stop it before closing persistence. */
  ownCloudBatchSchedule?: (stop: () => Promise<void>) => void;
  bindKaizenCloud?: (cloud: import("../scheduler/agent-jobs/kaizen-cloud.js").KaizenCloud) => void;
}

/** @implements spec/feature/github-issue-workflow.md — 操作面 */
export interface GithubIssueWorkflowApiDeps extends GithubRouterDeps {
  /** 設定レジストリが webhook secret の設定状況を読むためのストア。 */
  configRepo: GithubConfigRepo;
  optedInProjects: GithubAdminRouterDeps["optedInProjects"];
  /** 観測済み login の名簿 (信頼実行者の候補表示)。 */
  actors?: GithubAdminRouterDeps["actors"];
}

export type CoreDeps = CoreSessionDeps & CoreDelegationDeps & CoreRuntimeDeps;

/**
 * spawn のたびに引く役割表 (role-map-source.ts と同じ材料)。 カタログ・自動更新の変更は再起動なしで効く。
 * modelRoles 未注入なら codex は初期値 (INITIAL_ROLE_MODELS) で解決する。
 */
async function currentModelRoles(deps: Pick<CoreDeps, "modelRoles" | "modelCatalog">) {
  return buildRoleMap({ roles: await deps.modelRoles?.list() ?? [], catalog: await deps.modelCatalog.list(), nowMs: Date.now() }).roles;
}

export function registerCoreRoutes(app: Hono, deps: CoreDeps): void {
  const authorizeAdminWrite = adminActorGuard(deps.adminActorToken ?? null);
  // オートループの設定の書き込みに管理トークンを求める (org-key-budget.md §2・D9)。
  requireAdminForAutoLoopWrites(app, authorizeAdminWrite);
  // 組織キー予算の持ち主の口。 読み出しを含めて管理トークンを求める (CC-OKB-INV-09)。
  if (deps.orgBudgetAdmin) app.route("/v1/admin/budgets", orgBudgetsRouter({
    admin: deps.orgBudgetAdmin, authorize: authorizeAdminWrite,
    ...(deps.orgKeyActiveSessions ? { activeSessionsByCompany: deps.orgKeyActiveSessions } : {}),
  }));
  if (deps.ownerTickets) app.route("/v1/owner-tickets", ownerTicketsRouter({
    ownerTickets: deps.ownerTickets, authorize: authorizeAdminWrite,
  }));
  if (deps.launchProposals) app.route("/v1/launch-proposals", launchProposalsRouter({
    launchProposals: deps.launchProposals, authorize: authorizeAdminWrite,
  }));
  if (deps.ownerDeviceKeys) app.route("/v1/owner-device-keys", ownerDeviceKeysRouter({
    deviceKeys: deps.ownerDeviceKeys, authorize: authorizeAdminWrite,
  }));
  if (deps.ownerDeviceKeys && deps.ownerEntryReceipts && deps.launchProposals) {
    app.route("/v1/owner-entry", ownerEntryRouter({
      widgetCallerToken: deps.widgetCallerToken ?? null,
      deviceKeys: deps.ownerDeviceKeys,
      receipts: deps.ownerEntryReceipts,
      projectCodes: deps.projectCodes,
      sessions: deps.repo,
      taskStore: deps.taskStore,
      launchProposals: deps.launchProposals,
      enforceSessionSecret: () => deps.adminState.getEnforceSessionSecret(),
      deliverSessionInput: async (sessionId, text) => {
        const response = await app.request(`/v1/sessions/${encodeURIComponent(sessionId)}/inject`, {
          method: "POST",
          headers: {
            "content-type": "application/json",
            host: "127.0.0.1",
            ...(deps.widgetCallerToken ? { [WIDGET_CALLER_TOKEN_HEADER]: deps.widgetCallerToken } : {}),
          },
          body: JSON.stringify({ text, source: OWNER_WIDGET_INJECT_SOURCE }),
        });
        const data = await response.json().catch(() => null) as { ok?: boolean; ts?: number; error?: string } | null;
        if (!response.ok) {
          return {
            ok: false,
            status: response.status,
            error: typeof data?.error === "string" ? data.error : `http_${response.status}`,
          };
        }
        return { ok: true, status: response.status, ts: data?.ts };
      },
    }));
  }
  if (deps.ownerEntryReceipts && deps.launchProposals) {
    app.route("/v1/remote-owner-entry", remoteOwnerEntryRouter({
      remoteCallerToken: deps.remoteCallerToken ?? null,
      receipts: deps.ownerEntryReceipts,
      projectCodes: deps.projectCodes,
      sessions: deps.repo,
      launchProposals: deps.launchProposals,
    }));
  }
  if (deps.autoLoop) app.route("/v1/admin/auto-loop", autoLoopRouter(deps.autoLoop.repository, deps.projectCodes, deps.autoLoop.status, deps.autoLoop.effective));
  if (deps.taskflowTriage) {
    app.route("/v1/admin/taskflow-triage", taskflowTriageRouter(deps.taskflowTriage));
    app.route("/v1/admin/taskflow-confirmations", taskflowConfirmationsRouter(deps.taskflowTriage));
  }
  app.route("/v1/orbis", orbisRouter(createOrbisRuntime(deps.repo)));
  if (deps.actioChat) app.route("/v1/actio-chat", actioChatRouter(deps.actioChat));
  if (deps.sprintDialogues) app.route("/v1/sprint-dialogues", sprintDialoguesRouter(deps.sprintDialogues));
  if (deps.dailyGoals) {
    app.route("/v1/daily-goals", dailyGoalRunRouter(deps.dailyGoals, { isEnabled: () => deps.adminState.isWorkflowEnabled("daily_goal") }));
  }
  if (deps.controlCards) app.route("/v1/control", controlCardsRouter(deps.controlCards));
  if (deps.controlSession) app.route("/v1/control", controlSessionRouter(deps.controlSession));
  if (deps.desk) app.route("/v1/desk", deskRouter(deps.desk));
  if (deps.ioVoice) app.route("/v1/io", ioVoiceRouter(deps.ioVoice));
  if (deps.chores) {
    app.route("/v1/chores", choresRouter(deps.chores, { adminActorToken: deps.adminActorToken ?? null, internalActorToken: deps.internalActorToken ?? null, inputAuthority: deps.inputAuthority }));
  }
  if (deps.management) {
    app.route("/v1/management", managementRouter(deps.management));
    app.route("/v1/admin/management", managementAdminRouter(deps.management));
  }
  if (deps.gen5Status) app.route("/v1/gen5", gen5StatusRouter(deps.gen5Status));
  if (deps.autonomousLoopBreaker) app.route("/v1/autonomous-loop", autonomousLoopRouter(deps.autonomousLoopBreaker));
  if (deps.aiNotePublication) app.route("/v1/ai-notes", aiNotesRouter(deps.aiNotePublication));
  if (deps.serviceDeployed) app.route("/v1/events/service-deployed", serviceDeployedRouter(deps.serviceDeployed));
  if (deps.releasePublished) app.route("/v1/events/release-published", releasePublishedRouter(deps.releasePublished));
  if (deps.playtestReview) app.route("/v1/events/playtest-review", playtestReviewRouter(deps.playtestReview));
  if (deps.packageUpdates) app.route("/v1/events/package-updates", packageUpdatesRouter(deps.packageUpdates));
  app.route("/v1/harness/reliability", harnessReliabilityRouter({ repo: deps.repo, messages: deps.sessionMessages,
    questions: deps.pendingQuestions, projectCodes: deps.projectCodes, chat: deps.chat, run: deps.harnessRunClaude,
    ...(deps.openBountyEvents ? { openBountyEvents: deps.openBountyEvents } : {}) }));
  const sessionSpawn = deps.sessionSpawn ?? spawnSession;
  // Lictor で包んだセッションの通常の終了 (admin stop が使う)。
  const wrappedSessionStopDeps: WrappedSessionStopDeps = {
    repo: deps.repo,
    controlJobs: deps.controlJobs,
    endFlow: {
      repo: deps.repo,
      chat: deps.chat,
      config: deps.config,
      harnessAudit: deps.harnessAudit,
      usageFrames: deps.transcriptLogs,
      questionState: deps.channelDirectory,
      memoria: deps.memoria,
    },
  };
  // 会社ごとの同時セッション上限は、 組織キーのセッションだけを数える形に置き換えた (spec/feature/org-key-budget.md §6.1・
  // 持ち主の判断 D8)。 判定は組織キーで起動する経路 (相談 API の起動前の判定) だけが行い、 個人契約の起動 (admin spawn の CLI・
  // /v1/spawn・委託・cloud) は組織の上限で止めない。
  // 未回答の質問は blocker: 回答が来るまで自動 inject を出さない。
  const hasPendingQuestion = pendingQuestionProbe(deps.pendingQuestions);
  const consultationSafety = deps.harnessAudit ? createConsultationSafety({
    sessions: deps.repo, departments: deps.departments, useCases: deps.useCases, audit: deps.harnessAudit,
    roots: () => deps.adminState.getWorkspaceRoots(),
    ...(deps.consultApi?.safetyClassify ? { classify: deps.consultApi.safetyClassify } : {}),
  }) : null;
  if (consultationSafety) app.route("/v1/consultation-safety", consultationSafetyRouter(consultationSafety,
    async id => (await deps.repo.findSession(id))?.status === "active"));
  // Cc 経由の相談は CLI を使わず、 Cc が API を直接呼んで動かす (2026-12-06 持ち主の判断、
  // spec/feature/separate-account-session.md)。 回答は transcript-frame の受け口を通す (情報保護の判定・保存・中継)。
  // 受付の控え・止めた依頼者は Cc の DB に置く (Discord の受付は別プロセスでも同じ DB を開く)。
  // 費用は組織キー予算 (deps.orgBudget) で呼び出しごとに予約・精算する (cost_one_shot_calls には書かない)。
  const consultEnv = () => deps.consultApi?.env ?? process.env;
  const consultBlocks = () => deps.consultBlocks ?? null;
  app.route("/v1/admin/consult-blocks", consultBlocksRouter({ blocks: consultBlocks, authorize: authorizeAdminWrite }));
  // 相談の情報保護の判定が無ければ、 相談 API は動かさない (起動は 503)。
  const consultApi = consultationSafety ? createConsultApiRuntime({
    repo: deps.repo,
    transcriptLogs: deps.transcriptLogs,
    channelDirectory: deps.channelDirectory,
    consultationSafety,
    budget: deps.orgBudget ?? null,
    blocks: consultBlocks,
    transcriptRetentionDays: deps.consultApi?.transcriptRetentionDays ?? 7,
    env: consultEnv(),
    consultWorkspaceRoot: deps.consultWorkspaceRoot,
    ...(deps.consultKnowledgeContext ? { knowledgeContext: deps.consultKnowledgeContext } : {}),
    postFrame: async (sessionId, seq, frame) => {
      const response = await app.request(`/v1/sessions/${encodeURIComponent(sessionId)}/transcript-frame`, {
        method: "POST",
        headers: { "content-type": "application/json", host: "127.0.0.1" },
        body: JSON.stringify({ seq, ...frame }),
      });
      if (!response.ok) throw new Error(`transcript-frame ${response.status}`);
    },
    log: { info: (message) => consultApiLog.info(message), warn: (message) => consultApiLog.warn(message) },
    guidanceLog: consultGuidanceLog,
    ...(deps.consultApi?.fetcher ? { fetcher: deps.consultApi.fetcher } : {}),
    ...(deps.consultApi?.relayWaitMs !== undefined ? { relayWaitMs: deps.consultApi.relayWaitMs } : {}),
  }) : null;
  if (consultApi) eventBus.subscribe((event) => {
    return consultApi.handleEvent(event).catch((err) => {
      consultApiLog.warn({ err: (err as Error).message }, "consult-api event handling failed");
    });
  });
  /**
   * プロジェクトを持たない相談部署の起動 (API で動かす相談)。
   * - 依頼者は Discord / Slack の受付が確かめて控え (consult_intake_vouchers) に残した ID だけを使う。 HTTP の要求に
   *   書かれた依頼者 ID は認可に使わない (控えと食い違えば断る)。
   * - 受ける範囲 (本社: 持ち主・許した相手・人が手を入れた名簿の行 / 子会社: その子会社の受付が確かめた依頼者) と、
   *   止めた依頼者を確かめる (consult-api-requester.ts)。
   * - 相談の情報保護の判定が無い・キーが無いときは起動しない (個人のログインへは落とさない)。
   * - キーの後に組織キー予算の起動前の判定 (停止スイッチ → 止めた依頼者 → 依頼者の行 → 単価 → 上限と同時数) を通す
   *   (spec/feature/org-key-budget.md §6.1)。 断れば止めた記録を残し、 金額を出さない決まった文で返す。 予算の口が無ければ起動しない。
   */
  const launchConsultApiSession = async (input: {
    body: Record<string, unknown>;
    cwd: string;
    dialogueBlock: string | null;
    subsidiaryId: string | null;
    departmentId: string | null;
    requesterDiscordUserId: string | null;
  }): Promise<{ ok: true; sessionId: string; vendor: string; model: string } | { ok: false; error: string; status: 400 | 402 | 403 | 429 | 503 }> => {
    const { body } = input;
    if (!consultApi) return { ok: false, error: "consult_safety_unavailable", status: 503 };
    const orgBudget = deps.orgBudget ?? null;
    if (!orgBudget) return { ok: false, error: "org_budget_unavailable", status: 503 };
    const vouchers = deps.consultIntakeVouchers ?? null;
    if (!vouchers) return { ok: false, error: "consult_intake_unavailable", status: 503 };
    const voucherId = typeof body.consult_intake_voucher === "string" ? body.consult_intake_voucher.trim() : "";
    const voucher = voucherId ? await vouchers.redeem(voucherId, Math.floor(Date.now() / 1000)) : null;
    // 要求に書かれた依頼者 (前提データ・予算の判定に使った値) が控えと食い違えば断る。
    if (!voucher || (input.requesterDiscordUserId !== null
      && (voucher.platform !== "discord" || voucher.requester_id !== input.requesterDiscordUserId))) {
      return { ok: false, error: CONSULT_INTAKE_UNVERIFIED, status: 403 };
    }
    const requester = { platform: voucher.platform, id: voucher.requester_id };
    const acceptance = consultAcceptance({
      intake: { platform: voucher.platform, requesterId: voucher.requester_id, subsidiaryId: voucher.subsidiary_id },
      requestSubsidiaryId: input.subsidiaryId,
      // 止めた依頼者は組織キー予算の起動前の判定で断る (止めた記録を残すため)。
      blocked: false,
      authority: deps.inputAuthority ? deps.inputAuthority(requester.platform, requester.id) : null,
      roster: (await deps.staff?.find(requester.platform, requester.id)) ?? null,
    });
    if (!acceptance.ok) return { ok: false, error: acceptance.error, status: 403 };
    const target = await resolveConsultApiLaunchTarget(body);
    if (!target.ok) return { ok: false, error: target.error, status: target.status };
    const keys = separateAccountKeyPresence();
    if (!(target.target.vendor === "anthropic" ? keys.anthropic : keys.openai)) {
      return { ok: false, error: SEPARATE_ACCOUNT_UNCONFIGURED, status: 503 };
    }
    const admission = await orgBudget.admitLaunch({
      platform: requester.platform,
      requesterId: requester.id,
      subsidiaryId: input.subsidiaryId,
      vendor: target.target.vendor,
      model: target.target.model,
      blocked: (await consultBlocks()?.has(requester.platform, requester.id)) ?? false,
    });
    if (!admission.ok) {
      consultApiLog.warn(`consult-api launch refused by the organization budget reason=${admission.reason}`);
      const refusal = orgBudgetRefusalResponse(admission.reason);
      return { ok: false, error: refusal.error, status: refusal.status };
    }
    // 重複した相談の近道: 公開済みの相談から似たものを選び、 初回指示に添える (セッションは必ず起動する)。
    const duplicateBlock = deps.publishedConsultations
      ? duplicateShortcutBlock(findDuplicateCandidates(
        [readConsultIntakeRequest(body)?.values.topic ?? "", typeof body.prompt === "string" ? body.prompt : ""].join("\n"),
        await deps.publishedConsultations.listPublished(PUBLISHED_CONSULTATION_SCAN_LIMIT),
      ))
      : null;
    const startupText = [
      input.dialogueBlock ?? "",
      duplicateBlock ?? "",
      typeof body.prompt === "string" && body.prompt.trim() ? body.prompt : "",
    ].filter(Boolean).join("\n\n");
    const sessionId = await registerConsultApiSession({ repo: deps.repo, emit: (event) => eventBus.emit(event) }, {
      cwd: input.cwd,
      target: target.target,
      scope: acceptance.scope,
      requester,
      subsidiaryId: input.subsidiaryId,
      departmentId: input.departmentId,
      requesterDiscordUserId: requester.platform === "discord" ? requester.id : null,
      // 相談部屋の場所も受付が確かめた値を使う。
      sourceDiscordGuildId: voucher.guild_id,
      sourceDiscordChannelId: voucher.channel_id,
      startupTaskText: startupText || null,
      orgBudget: admission.mark,
    });
    void consultApi.start(sessionId, startupText || "相談を始めます。");
    return { ok: true, sessionId, vendor: target.target.vendor, model: target.target.model };
  };
  /** 相談の呼び出し先。 起動要求がテンプレート・provider・モデルを明示していればそれに従い、 無ければ役職で決める。 */
  const resolveConsultApiLaunchTarget = async (body: Record<string, unknown>) => {
    const text = (value: unknown) => (typeof value === "string" && value.trim() ? value.trim() : null);
    const templateName = text(body.template);
    const explicitProvider = templateName
      ? (await deps.delegation.findTemplateByCallName(templateName))?.target_provider ?? null
      : text(body.provider);
    if (templateName && !explicitProvider) return { ok: false as const, error: `unknown template: ${templateName}`, status: 400 as const };
    const explicitModel = text(body.model)
      ?? (templateName ? (await deps.delegation.findTemplateByCallName(templateName))?.model ?? null : null);
    if (explicitProvider || explicitModel) {
      const provider = explicitProvider ?? "claude";
      const role = resolveTemplateModel({ provider, model: explicitModel, roles: await currentModelRoles(deps) });
      if (!role.ok) return { ok: false as const, error: role.error, status: 400 as const };
      const explicit = explicitConsultApiTarget({ provider, modelId: role.model });
      if (explicit.ok && explicit.target.vendor === "openai" && !consultOpenAiEnabledFromEnv(consultEnv())) {
        return { ok: false as const, error: CONSULT_API_OPENAI_DISABLED, status: 503 as const };
      }
      return explicit.ok ? explicit : { ...explicit, status: 400 as const };
    }
    const astra = resolveTemplateModel({ provider: "codex", model: "astra", roles: await currentModelRoles(deps) });
    const resolved = resolveConsultApiTarget({
      roleTitle: readConsultIntakeRequest(body)?.values.role_title ?? null,
      env: consultEnv(),
      astraModel: astra.ok ? astra.model : null,
      openAiEnabled: consultOpenAiEnabledFromEnv(consultEnv()),
    });
    return resolved.ok ? resolved : { ...resolved, status: 503 as const };
  };
  // ワークフローに属する API は、 設定で無効なら 404 ではなく 409 + 理由を返す。
  // 判定はリクエストごとの都度解決なので、 設定変更が再起動なしで次から効く。
  const gate = (key: Parameters<typeof workflowGate>[0]) =>
    workflowGate(key, () => deps.adminState.isWorkflowEnabled(key));
  // Hono は登録順にハンドラを評価するので、 ゲートは対象ルートより先に置く。
  const gateRoutes = (key: Parameters<typeof workflowGate>[0], prefixes: readonly string[]) => {
    for (const prefix of prefixes) {
      app.use(prefix, gate(key));
      app.use(`${prefix}/*`, gate(key));
    }
  };
  gateRoutes("task", ["/v1/taskflow", "/v1/tasks", "/v1/knowledge-flow"]);
  gateRoutes("test", ["/v1/testing", "/v1/confirm"]);
  gateRoutes("review", ["/v1/prs", "/v1/admin/revisor", "/v1/admin/revisor-auto-submit"]);
  const startupPolicyDeps: PolicyDeps = {
    repo: deps.repo,
    majorInject: deps.majorInjectEditor?.resolve,
    resolveContextLinks: deps.resolveContextLinks,
    projectCodes: deps.projectCodes,
    resolveWorkspaceRoots: () => deps.adminState.getWorkspaceRoots(),
    ...(deps.openBountyEvents ? { openBountyEvents: deps.openBountyEvents } : {}),
    resolveProjectStartupWorkflow: async (repoPath, repoOrigin) => {
      if (!deps.revisorAdmin) return "unknown";
      return selectProjectStartupWorkflow(await deps.revisorAdmin.listRepositories(), repoPath, repoOrigin);
    },
  };
  mountRouteGroups([{ name: "session-runtime", mount: () => {
  app.route("/v1/sessions", sessionPushCheckRouter({ sessions: deps.repo, revisor: deps.revisorAdmin,
    workspaceRoots: () => deps.adminState.getWorkspaceRoots(), notifyProjectPushed: deps.projectNotice?.notifyPushed }));
  app.route(
    "/v1/sessions",
    sessionsRouter({
      ...startupPolicyDeps,
      injectReceivers: wsReceivers,
      controlJobs: deps.controlJobs,
      tasks: deps.tasks,
      taskStore: () => deps.taskStore,
      consultationSafety: consultationSafety ?? undefined,
      syncInstructionFragments: deps.syncInstructionFragments,
      isPrivateConsultation: deps.isPrivateConsultation,
      escalations: deps.escalations,
      chat: deps.chat,
      config: deps.config,
      processManager: deps.processManager,
      sessionTaskRecords: deps.sessionTaskRecords,
      transcriptLogs: deps.transcriptLogs,
      delegation: deps.delegation,
      channelDirectory: deps.channelDirectory,
      inputAuthority: deps.inputAuthority,
      adminActorToken: deps.adminActorToken ?? null,
      internalActorToken: deps.internalActorToken ?? null,
      widgetCallerToken: deps.widgetCallerToken ?? null,
      ownerStampToken: deps.ownerStampToken ?? null,
      sessionMessages: deps.sessionMessages,
      sessionMessageReads: deps.sessionMessageReads,
      projectSessionEvent: deps.projectSessionEvent,
      // 全体設定を部署の出力方針で上書きする (spec/feature/departments.md §9.4)。
      isThinkingEnabled: async (sessionId) => isOutputEnabled(
        await resolveSessionOutputMode({
          sessionDepartmentId: async (id) => (await deps.repo.findSession(id))?.department_id ?? null,
          departmentSettingsJson: async (id) => (await deps.departments?.find(id))?.settings_json ?? null,
          departmentIdentity: async (id) => (await deps.departments?.find(id)) ?? null,
        }, sessionId, "thinking"),
        deps.adminState.getThinkingMessagesEnabled(),
      ),
      resolveCcWorkflowEnabled: () => deps.adminState.getCcWorkflowEnabled(),
      summarizePromptTitle: deps.harnessRunClaude ? createHaikuPromptTitleSummarizer((prompt, options) => runAvailableText(prompt, { tier: "low", timeoutMs: options?.timeoutMs })) : undefined,
      // 部署の起動時の注入方針 (departments.md §9.5)。 壊れた設定は全部送る側へ倒す (表示の出し分けだけで権限には効かない)。
      departmentStartupInject: async (departmentId) => {
        const department = await deps.departments?.find(departmentId);
        if (!department) return "full";
        try {
          return parseDepartmentSettings(department.settings_json).startup_inject;
        } catch {
          return "full";
        }
      },
      harnessAudit: deps.harnessAudit,
      succession: deps.succession,
      repoAgents: deps.repoAgents,
      ownerTickets: deps.ownerTickets,
      launchProposals: deps.launchProposals,
    }),
  );
  app.route("/v1/push", pushRouter({ repo: deps.webPush, service: deps.webPushService }));
  app.route("/v1/processes", processesRouter({ manager: deps.processManager, repo: deps.processes }));
  app.route(
    "/v1/reports",
    reportsRouter({
      repo: deps.repo,
      config: deps.config,
      questionState: deps.channelDirectory,
    }),
  );
  app.route(
    "/v1/session-logs",
    sessionLogsRouter({
      resolveWorkspaceRoots: () => deps.adminState.getWorkspaceRoots(),
      // 語彙の正本は project code registry。 session-log 側にコピーを持たない。
      resolveProjectNames: () => deps.projectCodes.list().map((row) => row.project),
    }),
  );
  } }, { name: "knowledge-and-work", mount: () => {
  app.route("/v1/setup", setupRouter({ toolPath: deps.toolPath, url: deps.publicUrl }));
  app.route("/v1/skills", skillsRouter({
    skills: deps.skills,
    catalog: deps.skillCatalog
      ?? new SkillCatalogStore(() => deps.adminState.getWorkspaceRoot()),
  }));
  const subsidiaryPatrolDefaults = deps.subsidiaryPatrolDefaults;
  const subsidiaryRepoForRules = deps.subsidiary;
  const patrolInherit = async (subsidiaryId: string) => {
    const row = await subsidiaryPatrolDefaults?.get(subsidiaryId);
    const parsed = row ? parseSubsidiaryDefaults(row.config) : null;
    return parsed?.ok ? parsed.defaults : null;
  };
  const ruleOwners = subsidiaryRepoForRules && subsidiaryPatrolDefaults
    ? { exists: async (id: string) => Boolean(await subsidiaryRepoForRules.find(id)), defaults: patrolInherit }
    : undefined;
  app.route("/v1/rules", rulesRouter({ rules: deps.rules, versions: deps.ruleVersions, patrol: deps.patrolApi, owners: ruleOwners }));
  // 子会社単位の巡回 (spec/plan/2026-10-15-patrol-subsidiary-rules-design.md)。 子会社の /patrol はここだけを呼ぶ。
  if (subsidiaryRepoForRules && subsidiaryPatrolDefaults && deps.patrolApi) {
    const patrolApi = deps.patrolApi;
    app.route("/v1/subsidiaries", subsidiaryPatrolRouter({
      rules: deps.rules,
      versions: deps.ruleVersions ?? null,
      defaults: subsidiaryPatrolDefaults,
      sources: patrolApi.sources,
      subsidiary: async (id) => {
        const row = await subsidiaryRepoForRules.find(id);
        return row ? { name: row.name } : null;
      },
      serializeRule: async (r) => serializeRule(r, patrolApi.runs, patrolApi.sources, r.subsidiary_id ? await patrolInherit(r.subsidiary_id) : null),
      cancelInFlight: async (ruleId, reason, now) => patrolApi.runs.cancelInFlight(ruleId, reason, now),
    }));
  }
  app.route(
    "/v1/library",
    libraryRouter({ resolveWorkspaceRoots: () => deps.adminState.getWorkspaceRoots() }),
  );
  app.route("/v1/stat", statRouter({ stats: deps.stats, sessions: deps.repo }));
  // 版の照会は読み取りだけ。 Revisor が正本で、 Cc は project_codes で「誰に聞くか」を決める。
  app.route("/v1/service-versions", serviceVersionsRouter({
    projectCodes: deps.projectCodes,
    versions: deps.revisorServiceVersions,
    inspectRepo: async (cwd) => {
      const inspected = await inspectImplementationRepo(cwd);
      return { repoPath: inspected.repoPath, repoOrigin: inspected.repoOrigin };
    },
  }));
  app.route("/v1/prs", prsRouter({
    prs: deps.prs,
    revisor: deps.revisorLocalPrs,
    submitLocalPr: deps.submitLocalPr,
    sessions: deps.repo,
    staff: deps.staff,
    inputAuthority: deps.inputAuthority,
    revisorMerger: deps.revisorLocalPrMerger,
    revisorCloser: deps.revisorLocalPrCloser,
    revisorPromoter: deps.revisorLocalPrPromoter,
    submitDirectLocalPr: deps.submitDirectLocalPr,
    // マージ認可の土台。 セッションの申告ではなく、 運用側が登録した管理集合を見る
    // (spec/feature/local-pr-merge-authorization.md)。
    managedProjects: {
      isRegisteredProject: (repoOrigin) => deps.projectCodes.findByRepoOrigin(repoOrigin) !== null,
      isTeamRepo: async (repoOrigin) => {
        const target = normalizeRepoOrigin(repoOrigin).toLowerCase();
        if (!target) return false;
        return ((await deps.teams?.listRepoAssignments()) ?? [])
          .some((row) => normalizeRepoOrigin(row.repo_origin).toLowerCase() === target);
      },
    },
  }));
  if (deps.githubIssueWorkflow) {
    const github = deps.githubIssueWorkflow;
    app.route("/v1/github", githubRouter({ ...github, notifyTeamUpdate: async (repo, event, action) => {
      for (const row of (await deps.teams?.listRepoAssignments()) ?? []) {
        if (normalizeRepoOrigin(row.repo_origin).toLowerCase() !== repo.toLowerCase()) continue;
        eventBus.emit({ type: "team.card_requested", team_id: row.team_id, kind: "github-update",
          title: "GitHub 更新", body: [repo, event, action].filter(Boolean).join(" · "), ts: Math.floor(Date.now() / 1000) });
      }
    },
    // GLab チームのリポの PR から Praeforma の仕様下書きを作る (ジョブを積むだけ。 処理は Hub worker)。
    onPullRequest: (repo, payload) => {
      void enqueueGlabSpecDraft(repo, payload).catch((error: unknown) => {
        glabSpecLog.warn(`glab spec draft enqueue failed: ${error instanceof Error ? error.name : "error"}`);
      });
    } }));
    app.route("/v1/admin/github", githubAdminRouter({
      config: github.config,
      optedInProjects: github.optedInProjects,
      actors: github.actors,
    }));
  }
  // LINE webhook の管理 API (spec/feature/line-webhook-relay.md §管理 API と設定画面)。 AdminState.store が暗号化する。
  const readLineTargetsSetting = (): string | null => {
    try {
      return deps.adminState.store.get(LINE_WEBHOOK_TARGETS_KEY);
    } catch {
      return null;
    }
  };
  app.route("/v1/admin/line-webhook", lineWebhookAdminRouter({
    targets: () => readLineWebhookTargets(readLineTargetsSetting()),
    store: deps.adminState.store,
    talkLinks: deps.lineTalkLinks ?? new MemoryLineTalkLinkStore(),
    readTargetsSetting: readLineTargetsSetting,
    writeTargetsSetting: (entries) => deps.adminState.store.set(LINE_WEBHOOK_TARGETS_KEY, JSON.stringify(entries)),
  }));
  // Discord チャット中継の中継トークン (spec/feature/discord-chat-relay.md §中継トークン)。 LINE と同じ置き場所・扱い。
  app.route("/v1/admin/discord-chat-relay", discordChatRelayAdminRouter({
    targets: () => {
      try {
        return readDiscordChatRelayTargets(deps.adminState.store.get(DISCORD_CHAT_RELAY_TARGETS_KEY));
      } catch {
        return [];
      }
    },
    store: deps.adminState.store,
  }));
  if (deps.developerTools) app.route("/v1/developer-tools", developerToolsRouter(deps.developerTools, {
    projects: () => deps.projectCodes.list().map(({ code, project, repo_path }) => ({ code, project, repo_path })),
    workspaceRoots: () => deps.adminState.getWorkspaceRoots(),
    ccRoot: process.cwd(),
  }));
  if (deps.implementationTools) {
    app.route(
      "/v1/implementation-tools",
      implementationToolsRouter({ tools: deps.implementationTools,
        requestPolicyRefresh: (id) => requestStartupPolicyRefresh(startupPolicyDeps, id) }),
    );
  }
  // 設定レジストリ (W5): DB / env にしかない設定を 1 本の API に集約して出す。
  {
    const bindings = {
      meta: deps.adminState.store,
      discord: deps.discordConfig,
      slack: deps.slackConfig,
      revisor: deps.revisorConfig,
      github: deps.githubIssueWorkflow?.configRepo,
      secretBox: deps.secretBox,
    };
    app.route(
      "/v1/admin/settings",
      settingsRouter({
        reader: createSettingsDbReader(bindings),
        writer: createSettingsDbWriter(bindings),
        authorizeWrite: authorizeAdminWrite,
        onChanged: async (keys) => {
          if (keys.some((key) => key === "delegation.invoice_skill_command"
            || key === "delegation.partner_display_name")) {
            await refreshDelegationIdentifierTemplates(deps.delegation, deps.adminState.getDelegationIdentifiers())
              .catch((error: unknown) => delegationSettingsLog.warn({ err: (error as Error).message }, "delegation identifier template refresh failed"));
          }
        },
      }),
    );
  }
  // Revisor の workflow token 設定 (Discord/Slack の bot token と同じ扱い: 暗号化して DB)。
  if (deps.revisorConfig && deps.secretBox) {
    app.route("/v1/admin/revisor", revisorAdminRouter({ config: deps.revisorConfig, secretBox: deps.secretBox }));
  }
  app.route("/v1/taskflow", taskflowRouter({
    store: deps.taskStore,
    state: deps.taskflowState,
    sessions: deps.repo,
    delegation: deps.delegation,
    prs: deps.prs,
    transcripts: deps.transcriptLogs,
    enforceSessionSecret: () => deps.adminState.getEnforceSessionSecret(),
  }));
  // ナレッジフローの記事 task。 ワーカーはセッションを持たずに記事番号で呼ぶ (slack-knowledge-flow.md KF-8)。
  app.route("/v1/knowledge-flow", knowledgeFlowTasksRouter({
    store: deps.taskStore,
    repoPath: () => deps.projectCodes.findByCode("Cc")?.repo_path ?? null,
  }));
  // ワーカーが受け入れた段階の委託 run を閉じ、 入力待ちで残る委託先を止める (同 KF-8)。
  app.route("/v1/knowledge-flow", knowledgeFlowRunsRouter({
    findRun: (id) => deps.delegation.findRun(id),
    closeRun: (id, outcome) => deps.delegation.updateRunStatus(id, outcome, outcome === "failed" ? KNOWLEDGE_STAGE_ABANDONED_ERROR : null),
    childMetadata: async (sessionId) => {
      const session = await deps.repo.findSession(sessionId);
      return session ? session.metadata : undefined;
    },
    childStartedAt: async (sessionId) => {
      const session = await deps.repo.findSession(sessionId);
      return session ? session.started_at * 1000 : null;
    },
    stopProcesses: (metadata) => stopCompletedSessionProcesses(metadata),
    tendentiaCallerToken: deps.tendentiaCallerToken ?? null,
    headlessStartedAt: (run) => readStartedMarker(run.prompt_file_path),
  }));
  app.route("/v1/tasks", tasksRouter(deps.fallbackTasks));
  if (deps.director) {
    app.route("/v1/director", directorRouter({ service: deps.director }));
  }
  if (deps.confirmService) {
    app.route("/v1/confirm", confirmRouter({ service: deps.confirmService, testingClaims: deps.testingClaims }));
  }
  app.route("/v1/work", workRouter({ sessions: deps.repo, transcriptLogs: deps.transcriptLogs, resolveWorkspaceRoots: () => deps.adminState.getWorkspaceRoots() }));
  // 登録 checkout を前進させてよいかの照会 (読み取り専用)。 Revisor が fast-forward 前に叩く。
  // ワークフローゲートには載せない: ゲートの 409 は Revisor 側で allowed:false と区別できず、
  // 「掴み手が居ないのに降ろせない」 を無言の設定差で作ってしまうため。
  // testingClaims 未注入でも生やす: 404 だと呼び出し側が「未実装だから降ろしてよい」 と
  // 読み違えうるので、 生やしたうえで 503 + allowed:false で fail closed する。
  app.route("/v1/checkouts", checkoutsRouter({
      sessions: deps.repo,
      claims: deps.testingClaims,
      resolveWorkspaceRoots: () => deps.adminState.getWorkspaceRoots(),
      log: createChildLogger("checkout-lock-api"),
  }));
  } }, { name: "spawn-and-automation", mount: () => {
  app.route(
    "/v1/spawn",
    spawnRouter({
      cwd: deps.spawnTokenCwd,
      // 既定 cwd は env 固定の spawnDefaultCwd ではなくプライマリ workspace ルート
      // (実行時解決) を採用する。 設定 GUI での workspace root 変更が即反映される。
      resolveDefaultCwd: () => deps.adminState.getWorkspaceRoot(),
      isCostBlocked: async () => (await deps.costStatus?.())?.blocked ?? false,
      teams: deps.teams,
      adminActorToken: deps.adminActorToken ?? null,
    }),
  );
  app.route("/v1/machines", machinesRouter({ repo: deps.repo }));
  if (deps.domainReview) app.route("/v1/domain-review", domainReviewRouter(deps.domainReview));
  app.route(
    "/v1/project-codes",
    projectCodesRouter({
      repo: deps.projectCodes,
      resolveWorkspaceRoots: () => deps.adminState.getWorkspaceRoots(),
      teams: deps.teams,
      subsidiaries: deps.subsidiary,
      revisor: deps.revisorAdmin,
      armProjectNotice: deps.projectNotice?.arm,
    }),
  );
  const sidecarRecords = deps.sidecarRecords;
  if (sidecarRecords) {
    app.route("/v1/delegation/sidecar", delegationSidecarRouter({
      records: sidecarRecords,
      classifier: deps.sidecarClassifier === undefined ? createRuleBasedSidecarClassifier() : deps.sidecarClassifier,
      listRunsByParentSession: (sessionId) => deps.delegation.listRunsByParentSession(sessionId, 500),
      conversations: deps.conversations,
      resolveScope: async (sessionId) => readSubsidiaryId((await deps.repo.findSession(sessionId))?.metadata ?? null) ?? "",
      now: () => Date.now(),
    }));
  }
  const authorizeCloudSubmit = async (sessionId: string, scope: { subsidiaryId: string | null }): Promise<void> => {
    if ((await deps.costStatus?.())?.blocked) {
      throw new Error("cloud_budget_exhausted");
    }
    if (await hasPendingQuestion(sessionId)) throw new Error("cloud_pending_human_question");
  };
  const cloudRoot = join(dirname(deps.config.dbPath), "cloud-work");
  const cloudRuntime = createCloudWorkRuntime({ root: cloudRoot, tasks: deps.taskStore, submitLocalPr: deps.submitDirectLocalPr });
  deps.bindKaizenCloud?.({
    runtime: cloudRuntime,
    authorize: async () => {
      if ((await deps.costStatus?.())?.blocked) throw new Error("cloud_budget_exhausted");
    },
  });
  // Unattended kicks reuse the creator session's budget/capacity/question gates.
  const cloudBatches = createCloudBatchKicker({ root: cloudRoot, tasks: deps.taskStore, runtime: cloudRuntime,
    authorizeKick: batch => authorizeCloudSubmit(batch.createdBySessionId, batch.scope) });
  const stopCloudBatchSchedule = startCloudBatchSchedule(cloudBatches, process.env);
  if (process.env.CONCORDIA_CLOUD_CONFIG_FILE && !deps.ownCloudBatchSchedule) {
    void stopCloudBatchSchedule();
    throw new Error("cloud_batch_schedule_owner_required");
  }
  const colab = deps.ownCloudBatchSchedule ? createColabRuntime({ root: cloudRoot, runtime: cloudRuntime, tasks: deps.taskStore,
    credentials: settingsColabCredentials(deps.adminState.store) }) : undefined;
  const aws = deps.ownCloudBatchSchedule ? createAwsRuntime({ root: cloudRoot, tasks: deps.taskStore }) : undefined;
  colab?.startRecovery();
  deps.ownCloudBatchSchedule?.(async () => {
    await Promise.all([colab?.close(), aws?.close(), stopCloudBatchSchedule()]);
    await cloudBatches.waitForIdle();
  });
  app.route("/v1/delegation/cloud", cloudWorkRouter({
    sessions: deps.repo,
    authorizeSubmit: authorizeCloudSubmit,
    runtime: cloudRuntime,
    batches: cloudBatches,
    colab,
    aws,
    enforceSessionSecret: () => deps.adminState.getEnforceSessionSecret(),
  }));
  app.route("/v1/delegation", delegationRouter({
    tendentiaCallerToken: deps.tendentiaCallerToken ?? null,
    adminActorToken: deps.adminActorToken ?? null,
    internalActorToken: deps.internalActorToken ?? null,
    inputAuthority: deps.inputAuthority,
    enforceSessionSecret: () => deps.adminState.getEnforceSessionSecret(),
    residents:deps.residentSidecars,
    sidecar: sidecarRecords
      ? {
          findSession: (sessionId) => deps.repo.findSession(sessionId),
          findTemplateByCallName: (callName) => deps.delegation.findTemplateByCallName(callName),
          listRunsByParentSession: (sessionId) => deps.delegation.listRunsByParentSession(sessionId, 500),
          records: sidecarRecords,
          now: () => Date.now(),
          resolveChildSpec: async () => {
            const template = await deps.delegation.findTemplateByCallName("sol-mid");
            const role = await deps.modelRoles?.find("codex","sol");
            return { ...ASTRA_WITH_SIDECAR_PROFILE.child,model:template?.model ?? role?.modelId ?? ASTRA_WITH_SIDECAR_PROFILE.child.model };
          },
        }
      : undefined,
    repo: deps.delegation,
    answeredQuestions: deps.pendingQuestions,
    service: deps.delegationService,
    sessions: deps.repo,
    prs: deps.prs,
    queue: deps.delegationQueue
      ? {
          maxConcurrency: () => deps.delegationQueue!.maxConcurrency(),
          activeCount: () => deps.delegationQueue!.activeCount(),
          queuedCount: () => deps.delegationQueue!.queuedCount(),
          position: (runId) => deps.delegationQueue!.position(runId),
          drain: () => deps.delegationQueue!.drain(),
        }
      : undefined,
    adminState: deps.adminState,
    taskStore: deps.taskStore,
    concordiaUrl: deps.publicUrl,
    workspaceRoots: () => deps.adminState.getWorkspaceRoots(),
    onTaskflowCompleted: deps.onTaskflowCompleted,
    syncForumTags: deps.syncDiscordForumTags,
    hasPendingQuestion,
  }));
  app.route("/v1/model-catalog", modelCatalogRouter({ repo: deps.modelCatalog,roles:deps.modelRoles,onRoleMapChanged:deps.onRoleMapChanged }));
  app.route("/v1/inquiry", inquiryRouter({
    sessions: deps.repo,
    config: deps.config,
    delegation: deps.delegation,
    hasPendingQuestion,
  }));
  if (deps.testingClaims) {
    app.route("/v1/testing", testingRouter({ claims: deps.testingClaims, sessions: deps.repo }));
  }
  if (deps.harnessRules) {
    app.route("/v1/harness-rules", harnessRulesRouter({ repo: deps.harnessRules }));
  }
  // 社員名簿 (役職権限登録リスト)。 spawn / end-session / キルスイッチの権限判定の正本。
  if (deps.staff) {
    app.route("/v1/staff", staffRouter({ repo: deps.staff, authorizeWrite: authorizeAdminWrite }));
  }
  if (deps.personalData) {
    app.route("/v1/privacy", privacyRouter({ ...deps.personalData, authorize: authorizeAdminWrite }));
  }
  if (deps.powerShellAudit) {
    app.route("/v1/powershell", powerShellAuditRouter(deps.powerShellAudit));
  }
  if (deps.relayHealth) {
    app.route("/v1/discord", relayHealthRouter(deps.relayHealth));
  }
  if (deps.teamDiscussionAttachments) {
    app.route("/v1/teams", teamDiscussionAttachmentsRouter(deps.teamDiscussionAttachments));
  }
  if (deps.teams) {
    app.route("/v1/teams", teamsRouter(deps.teams, authorizeAdminWrite, deps.teamMetrics, deps.subsidiary, deps.departments));
    app.route("/v1/teams", teamRoleAssignmentRouter(deps.teams, deps.assignTeamRole, deps.assignTeamRoleByTag));
  }
  if (deps.useCases && deps.useCaseService && deps.useCaseCorrections) {
    app.route("/v1/use-cases", useCasesRouter({
      repo: deps.useCases,
      service: deps.useCaseService,
      corrections: deps.useCaseCorrections,
    }));
    const useCases = deps.useCases;
    const departments = deps.departments;
    app.route("/v1/sessions", sessionCorrectionsRouter({
      corrections: deps.useCaseCorrections,
      lookup: {
        sessionDepartmentId: async (sessionId) => {
          const session = await deps.repo.findSession(sessionId);
          return session ? session.department_id ?? null : undefined;
        },
        department: async (id) => (await departments?.find(id)) ?? null,
        useCase: (id) => useCases.find(id),
      },
    }));
  }
  if (deps.requesterProfiles) {
    app.route("/v1/requester-profiles", requesterProfilesRouter({ repo: deps.requesterProfiles }));
  }
  // Test フォーラムの閉じたスレッドの一括削除 (削除は会社ごとの Bot がイベントで行う)。
  app.route("/v1/discord/test-forum", testForumAdminRouter({ emit: (event) => eventBus.emit(event) }));
  if (deps.privateChannels) {
    const privateChannels = deps.privateChannels;
    app.route("/v1/discord/private-channels", privateChannelsRouter({
      repo: privateChannels,
      // 閲覧者を省略したときは管理者 (設定の mention user) 1 名。
      adminUserId: () => deps.adminState.getMentionUserId(),
      emit: (event) => eventBus.emit(event),
    }));
  }
  if (deps.consultationPublications) {
    app.route("/v1/consultations", consultationsRouter({
      publications: deps.consultationPublications,
      ...(deps.privateConsultations ? { consultations: deps.privateConsultations } : {}),
      emit: (event) => eventBus.emit(event),
    }));
  }
  if (deps.consultationDrive) {
    app.route("/v1/consultations", consultationDriveRouter({ drive: deps.consultationDrive }));
  }
  if (deps.bountyIntake) {
    mountBountyRoutes(app, {
      intake: deps.bountyIntake,
      ...(deps.bountyOperator ? { verifyOperator: deps.bountyOperator } : {}),
      ...(deps.bountyFlow ? { flow: deps.bountyFlow } : {}),
    });
  }
  if (deps.departments && deps.departmentService) {
    app.route("/v1/departments", departmentsRouter({
      repo: deps.departments,
      service: deps.departmentService,
      isKnownProvider: (provider) => isSpawnProvider(provider),
      globalOutput: () => ({ thinking: deps.adminState.getThinkingMessagesEnabled() }),
      isActiveTemplate: async (callName) => Boolean((await deps.delegation.findTemplateByCallName(callName))?.is_active),
    }));
  }
  // kind 別 Inject マニュアル (delegation 協調コンテキストへ差し込む作業マニュアル)。
  // /v1/admin/* だが共通の認証 middleware は無い (loopback の信頼境界のみ)。
  if (deps.injectManuals) {
    app.route("/v1/admin/inject-manuals", injectManualsRouter({ repo: deps.injectManuals }));
  }
  if (deps.majorInjectEditor) {
    app.route("/v1/admin/inject-sources", injectSourcesRouter(deps.majorInjectEditor));
  }
  if (deps.harnessAudit && deps.harnessRules) {
    const conflux = new ConfluxService(deps.repo, deps.projectCodes);
    app.route("/v1/harness/conflux", harnessConfluxRouter(conflux));
    // 部署のユースケースが read-only なら編集と git の書き込みを止める
    // (spec/feature/dialogue-context.md §3)。 廃止したユースケースは強制しない。
    const isSessionUseCaseReadOnly = async (departmentId: string | null): Promise<boolean> => {
      if (!departmentId) return false;
      const department = await deps.departments?.find(departmentId);
      const useCase = department?.use_case_id ? await deps.useCases?.find(department.use_case_id) : null;
      return Boolean(useCase && useCase.archived_at === null && useCase.work_mode === "read-only");
    };
    app.route(
      "/v1/harness",
      harnessSessionRouter({
        ...(deps.openBountyEvents ? { openBountyEvents: deps.openBountyEvents } : {}),
        taskBranches: new TaskBranchService(deps.repo, undefined, (id, action) => conflux.gate(id, action),
          submittedPrStateReader({ revisor: deps.revisorLocalPrs, prs: deps.prs }),
          () => deps.adminState.getWorkspaceRoots(),
          () => deps.projectCodes.list().map(({ code, project, repo_path }) => ({ code, project, repo_path }))),
        projectPolicy: async (cwd) => {
          const inspected = await inspectImplementationRepo(cwd);
          const row = inspected.repoOrigin ? deps.projectCodes.findByRepoOrigin(inspected.repoOrigin) :
            deps.projectCodes.list().find((entry) => entry.repo_path.replace(/\\/g, "/").toLowerCase() === inspected.repoPath.replace(/\\/g, "/").toLowerCase());
          return { ddd: row?.ddd_enabled === 1, contract: row?.contract_enabled === 1, testsRequired: row?.tests_required === 1, ontimeTestsRequired: row?.ontime_tests_required === 1, registered: Boolean(row) };
        },
        audit: deps.harnessAudit,
        ...(deps.repoAgents ? { repoAgentGuidance: deps.repoAgents.onGateDenied } : {}),
        consultationSafety: consultationSafety ?? undefined,
        rules: deps.harnessRules,
        runClaude: deps.harnessRunClaude,
        blackbox: deps.harnessBlackbox,
        // 部署の自然文ルール (spec/feature/departments.md §6)。 廃止済みでも所属セッションには渡す。
        departmentRules: async (id) => {
          const department = await deps.departments?.find(id);
          return department ? { id: department.id, name: department.name, rules_text: department.rules_text } : null;
        },
        // outside-scope 述語のスコープ源: target_project (明示) → repo_path (暗黙) の leaf。
        sessionScope: async (id) => {
          const s = await deps.repo.findSession(id);
          if (!s) return null;
          return s.target_project ?? s.repo_path ?? null;
        },
        sessionContext: async (id) => {
          const s = await deps.repo.findSession(id);
          if (!s) return null;
          let metadata: Record<string, unknown> = {};
          try { metadata = s.metadata ? JSON.parse(s.metadata) as Record<string, unknown> : {}; } catch { /* allow unknown */ }
          const model = typeof metadata.model === "string" ? metadata.model : s.provider;
          const contract = parseContractMetadata(s.metadata);
          const projectPolicyRow = s.repo_origin ? deps.projectCodes.findByRepoOrigin(s.repo_origin) :
            deps.projectCodes.list().find((entry) => entry.repo_path.replace(/\\/g, "/").toLowerCase() === s.repo_path?.replace(/\\/g, "/").toLowerCase());
          const teamId = contract?.team?.value ?? s.team_id ?? null;
          const teamRow = teamId ? (await deps.teams?.find(teamId)) ?? null : null;
          const teamSettings = teamRow ? parseTeamSettings(teamRow) : null;
          const inquiryRun = await deps.delegation.findRun(
            typeof metadata.delegation_run_id === "string" ? metadata.delegation_run_id : "",
          );
          const configuredAskCall = (
            process.env.CONCORDIA_DIRECTOR_ASK_CALL_NAME ?? "sonnet-ask"
          ).trim() || "sonnet-ask";
          // 改名前 (claude-sonnet-5-ask) に起動した run も同じ問診テンプレとして扱う。
          const inquirySubject = inquiryRun
            && canonicalTemplateCallName(inquiryRun.call_name) === canonicalTemplateCallName(configuredAskCall)
            ? inquirySubjectFromTriggeredBy(inquiryRun.triggered_by)
            : null;
          const inquiryCaseId = inquirySubject
            ? (await deps.director?.resolveCaseIdForInquirySubject(inquirySubject)) ?? null
            : null;
          const inquiryCase = inquiryCaseId ? (await deps.director?.getCase(inquiryCaseId)) ?? null : null;
          const inquiryAllowedRunIds = inquiryCase?.steps
            .map((step) => step.delegation_run_id)
            .filter((id): id is string => typeof id === "string" && id.length > 0) ?? [];
          if (inquirySubject !== null && !inquiryCase) {
            // read-only 契約は張られるが case が引けない = 読み取りも 2 つの書き込み API も
            // 全部 deny になる (何もできない問診)。セッション側は shell を持たず自己診断
            // できないので、運用者が気付ける記録をここに残す。
            inquiryLog.warn(
              { session_id: id, run: inquiryRun?.id, caseId: inquiryCaseId },
              "inquiry session has no resolvable Director case; every read and write will be denied",
            );
          }
          let inquiryReadRoot: string | undefined;
          if (inquiryCaseId) {
            try {
              const args = JSON.parse(inquiryRun?.args_json ?? "{}") as Record<string, unknown>;
              inquiryReadRoot = typeof args.target_repo === "string" && args.target_repo.trim()
                ? args.target_repo.trim()
                : undefined;
            } catch {
              // fail-closed: 読み取り root を決められない以上ファイル読み取りは一切許可しない。
              // ただし問診セッション側は原因を自己診断できない (shell を持たない) ので、
              // 運用者が気付けるよう記録だけ残す。args 本文はパスを含み得るため出さない。
              inquiryLog.warn(
                { session_id: id, run: inquiryRun?.id, caseId: inquiryCaseId },
                "inquiry run args_json is malformed; denying all filesystem reads for this session",
              );
            }
          }
          return {
            model: `${s.provider}/${model}`,
            projectPolicy: { ddd: projectPolicyRow?.ddd_enabled === 1, contract: projectPolicyRow?.contract_enabled === 1, testsRequired: projectPolicyRow?.tests_required === 1, ontimeTestsRequired: projectPolicyRow?.ontime_tests_required === 1 },
            implUnlocked: metadata.impl_unlocked === true,
            isWorktree: typeof metadata.is_worktree === "boolean" ? metadata.is_worktree : undefined,
            contractComplete: isContractComplete(contract),
            contractScopeDirs: contract?.scope_dirs?.value,
            teamId,
            departmentId: s.department_id ?? null,
            useCaseReadOnly: await isSessionUseCaseReadOnly(s.department_id ?? null),
            teamTestPolicy: teamSettings?.test_policy,
            teamWorktreePolicy: teamSettings?.worktree,
            teamVisibility: teamSettings?.visibility,
            // 問診セッションかどうかは、そのセッションの自称ではなく起動時の
            // ask template + triggered_by で決める (director-inquiry-session.md §3)。
            readOnlyInquiry: inquirySubject !== null,
            inquiryCaseId: inquiryCaseId ?? undefined,
            inquiryApiBaseUrl: inquirySubject !== null ? concordiaBaseUrl() : undefined,
            inquiryReadRoot,
            inquiryAllowedRunIds,
          };
        },
        strongImplModels: () => deps.adminState.getHarnessStrongImplModels(),
        mainPushAllowlist: () => deps.adminState.getHarnessMainPushAllowlist(),
        mentionUserId: () => deps.adminState.getMentionUserId(),
        // TB-ROOT-CMD: 既定で有効。CONCORDIA_HARNESS_ROOT_COMMAND_RELAX=0 で従来の deny に戻す (復旧手段)。
        workspaceRootCommandRelaxRoots: () => process.env.CONCORDIA_HARNESS_ROOT_COMMAND_RELAX === "0"
          ? [] : deps.adminState.getWorkspaceRoots(),
        // TB-ROOT-DRIFT: ずれの記録はセッション metadata に 1 件上書き (管制の分類理由が読む)。
        recordRootCommandDrift: (sessionId, input) => deps.repo.updateMetadata(sessionId, (metadata) => ({
          ...metadata,
          [ROOT_COMMAND_DRIFT_KEY]: nextRootCommandDrift(readRootCommandDrift(JSON.stringify(metadata)), input,
            Math.floor(Date.now() / 1000)),
        })),
      }),
    );
  }
  if (deps.federation) {
    app.route("/v1/federation", federationRouter(deps.federation));
  }
  if (deps.subsidiary && deps.subsidiaryManager && deps.secretBox) {
    const subsidiaryRepo = deps.subsidiary;
    app.route("/v1/service-status", serviceStatusRouter({
      config: deps.discordConfig,
      exists: async (id) => Boolean(await subsidiaryRepo.find(id)),
      read: () => serviceStatusClient.get(),
    }));
    app.route(
      "/v1/subsidiaries",
      subsidiaryRouter({ repo: deps.subsidiary, delegationRepo: deps.delegation, manager: deps.subsidiaryManager, secretBox: deps.secretBox, runClaude: deps.harnessRunClaude, log: createChildLogger("subsidiary-api"), teams: deps.teams, discordRead: deps.subsidiaryDiscordRead }),
    );
  }
  } }]);
  // クロスサービス cost-feed (Anatomia の同名パネルを複製。送信元は両方へ push しうる)。
  // env 解決の singleton を使うので AppDeps への配線は不要。
  app.post("/v1/sweeper/run", async (c) => {
    await deps.sweeperRunOnce();
    return c.json({ ok: true });
  });

  // 管理 API: noise sessions の手動 truncate
  app.post("/v1/admin/truncate-sessions", async (c) => {
    const n = await deps.repo.truncateAllSessions();
    return c.json({ ok: true, deleted: n });
  });

  // 管理 API: lictor-wrapped セッションを新規 spawn する (Web UI / dashboard 用).
  // /v1/spawn と違って bearer token 不要 — Concordia の loopback 信頼境界に
  // 乗っかる (他の /v1/admin/* と同じ扱い). 同一プラットフォーム / 同一マシン
  // 用 — 他マシンへの spawn は将来 daemon-relay で扱う.
  // プロジェクトを持たない相談部署か (API で直接動かす相談。tech-consultation.md §6)。副作用は無い。
  const isProjectlessConsultDepartmentRow = async (department: DepartmentRow): Promise<boolean> => {
    try {
      const projects = parseDepartmentSettings(department.settings_json).projects;
      const useCase = department.use_case_id ? await deps.useCases?.find(department.use_case_id) ?? null : null;
      return isProjectlessConsultDepartment({ projects, useCase });
    } catch {
      return false;
    }
  };
  app.post("/v1/admin/spawn-session", async (c) => {
    let body: Record<string, unknown>;
    try {
      body = await c.req.json<Record<string, unknown>>();
    } catch {
      return c.json({ error: "invalid JSON" }, 400);
    }
    if (!isPlainObject(body)) return c.json({ error: "spawn request must be an object" }, 400);
    // Windows PowerShell can serialize Get-Content -Raw as an extended string.
    // Use its inline text only; never open a path supplied by the caller.
    const prompt = body.prompt;
    if (isPlainObject(prompt) && typeof prompt.PSPath === "string" && typeof prompt.value === "string") {
      body.prompt = prompt.value;
    } else if (prompt != null && typeof prompt !== "string") {
      return c.json({ error: "prompt must contain text" }, 400);
    }
    const mode: SpawnMode = body.mode === "window" ? "window" : "tab";
    // 子会社 Bot 由来の spawn は subsidiary_id を引き継ぎ、 spawn したセッションに焼く
    // (session.started 時に cwd で claim → metadata.subsidiary_id)。 これが無いと
    // 未タグ = 本社所有扱いになり、 自動生成された session チャンネルが本社側に出てしまう。
    const subsidiaryId = typeof body.subsidiary_id === "string" && body.subsidiary_id.trim() ? body.subsidiary_id.trim() : null;
    const testSurfaceId =
      typeof body.test_surface_id === "number" && Number.isInteger(body.test_surface_id) && body.test_surface_id > 0
        ? body.test_surface_id
        : null;
    // Correlation only: a Test Forum surface binds the spawned session back to
    // its thread, but never grants that interactive session Revisor authority.
    const requesterDiscordUserId =
      typeof body.requester_discord_user_id === "string" && /^\d{5,32}$/.test(body.requester_discord_user_id.trim())
        ? body.requester_discord_user_id.trim()
        : null;
    const sourceDiscordGuildId =
      typeof body.source_discord_guild_id === "string" && /^\d{5,32}$/.test(body.source_discord_guild_id.trim())
        ? body.source_discord_guild_id.trim()
        : null;
    const sourceDiscordChannelId =
      typeof body.source_discord_channel_id === "string" && /^\d{5,32}$/.test(body.source_discord_channel_id.trim())
        ? body.source_discord_channel_id.trim()
        : null;
    const requestedTeamValue = typeof body.team === "string" && body.team.trim() ? body.team.trim() : null;
    const requestedTeam = requestedTeamValue ? (await deps.teams?.findByIdOrSlug(requestedTeamValue)) ?? null : null;
    if (requestedTeamValue && !deps.teams) {
      return c.json({ error: "team_registry_unavailable" }, 503);
    }
    if (requestedTeamValue && !requestedTeam) {
      return c.json({ error: `unknown team: ${requestedTeamValue}` }, 400);
    }
    if (requestedTeam && requestedTeam.subsidiary_id !== subsidiaryId) {
      return c.json({ error: "team_not_owned_by_requested_organization" }, 400);
    }
    const requestedTeamId = requestedTeam?.id ?? null;
    // 部署 (spec/feature/departments.md §5): 所有会社・廃止・チームの所属部署を検証し、
    // 明示されなかった起動項目を部署の既定値で埋めた本体へ差し替える。 以降の
    // project / template / provider / model の読み取りはこの本体から行う。
    const requestedDepartmentValue = typeof body.department === "string" && body.department.trim()
      ? body.department.trim()
      : null;
    if (requestedDepartmentValue && !deps.departments) {
      return c.json({ error: "department_registry_unavailable" }, 503);
    }
    let requestedDepartmentId: string | null = null;
    let dialogueBlock: string | null = null;
    // 起点 (spec/feature/personal-contract-auto-stop.md): ルートは自分で self を付けない。入口が渡した行為者
    // (Discord・Slack の ID。内部トークンを付けた Bot の要求だけ) を持ち主の判定で引き直すか、WebUI の管理トークンが
    // 一致したときだけ self。連合の拠点の起動は other、行為者の分からない要求は self-automation。
    // 個人契約では self 以外を起動しない。判定は部署を解決した直後に行い、断る要求では依頼者の記録・事前ヒアリングを書かない。
    // 技術相談は T9b で API の直接呼び出しへ移した (組織名義のキーで動く consult-api のセッション。個人契約ではない)。
    // 相談部署への起動は、相談として API で起動するか (下の projectlessConsult) が決まってから判定する。API で起動しない
    // (CLI に落ちる) 要求は、ほかの起動と同じく起点で断る。依頼者は T9b の受付の控え (voucher) で確かめる。
    const launchOrigin = requestLaunchOrigin(c, body, deps, { acceptRemoteCaller: true });
    const launchRefusal = personalContractLaunchRefusal(launchOrigin.origin);
    let consultApiCandidate = false;
    if (deps.departments) {
      const department = await resolveDepartmentLaunch(deps.departments, {
        departmentId: requestedDepartmentValue,
        organizationId: subsidiaryId,
        teamDepartmentId: requestedTeam?.department_id ?? null,
        request: readSpawnLaunchRequest(body),
        applyDefaults: true,
        // 部署未指定の起動は会社の既定部署 (本社なら総務) に入れる (departments.md §9.2)。
        useOrganizationDefault: true,
      });
      if (!department.ok) {
        return c.json({ error: department.error }, department.error === "department_not_found" ? 404 : 400);
      }
      consultApiCandidate = department.department !== null && await isProjectlessConsultDepartmentRow(department.department);
      if (launchRefusal && !consultApiCandidate) return launchRefusalResponse(c, launchOrigin, launchRefusal);
      if (department.department) {
        body = applySpawnLaunch(body, department.launch);
        requestedDepartmentId = department.department.id;
        // 部署のユースケースの前提データ (dialogue-context.md §5)。 依頼者メモの中身は
        // このブロックにだけ入り、 ログへは出さない。
        if (deps.useCases && deps.useCaseCorrections && deps.requesterProfiles) {
          const useCases = deps.useCases;
          const corrections = deps.useCaseCorrections;
          const profiles = deps.requesterProfiles;
          const requesterDisplayName = typeof body.requester_display_name === "string"
            ? body.requester_display_name.trim().slice(0, 100)
            : "";
          const intakes = deps.consultationIntakes;
          dialogueBlock = (await buildLaunchContext({
            useCase: (id) => useCases.find(id),
            corrections: (useCaseId, organizationId, limit) => corrections.listForLaunch(useCaseId, organizationId, limit),
            findRequester: (identity) => profiles.find(identity),
            // 事前ヒアリングの技術レベル・役職は次回の既定値、 4 項目は相談ごとの記録 (tech-consultation.md §3)。
            saveRequesterDefaults: async (identity, fields) => { await profiles.upsert(identity, fields); },
            ...(intakes ? { recordIntake: async (input: Parameters<ConsultationIntakesRepo["record"]>[0]) => { await intakes.record(input); } } : {}),
          }, {
            department: department.department,
            requester: requesterDiscordUserId
              ? { platform: "discord", userId: requesterDiscordUserId, displayName: requesterDisplayName }
              : null,
            intake: readConsultIntakeRequest(body),
          })).block;
        }
        // 話し方 (departments.md §9.8)。 ユースケースが無い総務でも足す。 設定は resolveDepartmentLaunch で検証済み。
        const audienceBlock = audienceGuidanceBlock(parseDepartmentSettings(department.department.settings_json).audience);
        if (audienceBlock) dialogueBlock = [dialogueBlock, audienceBlock].filter(Boolean).join("\n\n");
      }
    }
    {
      // 部署の登録が無い構成でも、ここまでに起点で断る (下の処理は記録や作業場所を作る)。
      if (launchRefusal && !consultApiCandidate) return launchRefusalResponse(c, launchOrigin, launchRefusal);
    }
    if (requestedDepartmentId && consultationSafety) {
      const safety = await consultationSafety.check({ sessionId: `department:${requestedDepartmentId}`, phase: "prompt",
        text: JSON.stringify({ instruction: body.initial_instruction ?? body.prompt ?? "", intake: readConsultIntakeRequest(body) }) });
      if (safety.blocked) return c.json({ error: "consultation_policy_blocked", reason: safety.reason }, 403);
    }
    const projectName = typeof body.project === "string" ? body.project.trim() : "";
    const requestedBranch = typeof body.branch === "string" ? body.branch.trim() : undefined;
    const requestedWorktree = body.worktree;
    let projectCwd: string | null = null;
    if (projectName) {
      if (!/^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$/.test(projectName)) {
        return c.json({ error: `invalid project name: ${projectName}` }, 400);
      }
      for (const root of deps.adminState.getWorkspaceRoots()) {
        const candidate = resolve(root, projectName);
        if (await access(candidate).then(() => true, () => false)) {
          projectCwd = candidate;
          break;
        }
      }
      if (!projectCwd) {
        return c.json({ error: `project not found under workspace roots: ${projectName}` }, 404);
      }
      if (typeof body.cwd === "string" && body.cwd.trim()) {
        return c.json({ error: "cwd and project are mutually exclusive (project fixes the cwd)" }, 400);
      }
    }
    const explicitCwd = typeof body.cwd === "string" && body.cwd.trim() ? body.cwd.trim() : null;
    // プロジェクトを持たない相談部署は、 Cc が API を直接呼んで動かす相談として起動する (CLI・Lictor を起動しない。
    // 2026-12-06 持ち主の判断、 spec/feature/separate-account-session.md)。 子会社は作業領域の指定を受け付けない
    // (spec/feature/tech-consultation.md §6)。
    const projectlessConsult = deps.departments && requestedDepartmentId
      ? await resolveProjectlessConsultLaunch({
        subsidiaryId,
        department: await deps.departments.find(requestedDepartmentId),
        specifiedScope: [
          ...(projectName ? ["project"] : []),
          ...(explicitCwd ? ["cwd"] : []),
          ...(requestedTeam ? ["team"] : []),
          ...(requestedBranch ? ["branch"] : []),
          ...(requestedWorktree !== undefined && requestedWorktree !== false ? ["worktree"] : []),
          ...(body.inject_prompt === true ? ["inject_prompt"] : []),
        ],
        roleTitle: readConsultIntakeRequest(body)?.values.role_title ?? null,
        requesterDiscordUserId,
      }, {
        useCase: async (id) => await deps.useCases?.find(id) ?? null,
        workspaceRoot: deps.consultWorkspaceRoot,
      })
      : { kind: "none" as const };
    if (projectlessConsult.kind === "error") return c.json({ error: projectlessConsult.error }, projectlessConsult.status);
    // 相談として API で起動するもの (consult-api のセッション) は個人契約の起動ではない。それ以外は起点で断る。
    if (launchRefusal && projectlessConsult.kind !== "consult-workspace") return launchRefusalResponse(c, launchOrigin, launchRefusal);
    if (projectlessConsult.kind === "consult-workspace") {
      const launched = await launchConsultApiSession({
        body,
        cwd: projectlessConsult.cwd,
        dialogueBlock,
        subsidiaryId,
        departmentId: requestedDepartmentId,
        requesterDiscordUserId,
      });
      return launched.ok
        ? c.json({ ok: true, session_id: launched.sessionId, pid: null, injected_prompt: true, project: null, cwd: projectlessConsult.cwd,
          consult_api: { vendor: launched.vendor, model: launched.model } })
        : c.json({ error: launched.error }, launched.status);
    }
    let teamCwd: string | null = null;
    if (requestedTeam && !projectCwd && !explicitCwd) {
      const resolvedTeamCwd = await resolveTeamSpawnCwd({
        teamName: requestedTeam.name,
        repoOrigins: await deps.teams!.repos(requestedTeam.id),
        workspaceRoots: deps.adminState.getWorkspaceRoots(),
      });
      if (!resolvedTeamCwd.ok) return c.json({ error: resolvedTeamCwd.error }, 400);
      teamCwd = resolvedTeamCwd.cwd;
    }
    const userPrompt = [
      dialogueBlock ?? "",
      typeof body.prompt === "string" && body.prompt.trim() ? body.prompt : "",
    ].filter(Boolean).join("\n\n");
    const restriction = projectName
      ? [
          `## 作業範囲の制限 (Concordia spawn)`,
          `このセッションはプロジェクト「${projectName}」専用です。`,
          `- 作業は cwd (${projectCwd}) 配下のみ。他のリポジトリ / ディレクトリの読み書き・commit・push は禁止。`,
          `- ${projectName} 以外の作業を指示された場合は、実行せずその旨を報告すること。`,
        ].join("\n")
      : "";
    // Memoria の既存タスクを起点に起動する経路 (spec/feature/teams.md §2)。
    // 選んだタスクは ①current_task として登録 ②本文を初回 prompt に載せる
    // ③正常終了時に done にする、の 3 つを担う。 Memoria が引けなくても spawn は
    // 続行し、タスク連携だけを諦める (起動できない方が困る)。
    if (body.memoria_task_id != null && deps.taskStore.create) {
      return c.json({ error: "Memoria task spawn is retired in v3.0; import the task to Actio and pass its reference" }, 409);
    }
    const memoriaTask = await resolveSpawnMemoriaTask(deps, body.memoria_task_id);
    if (memoriaTask.error) return c.json({ error: memoriaTask.error }, 400);
    const taskPrompt = memoriaTask.task
      ? [
          `## 今回のタスク (Memoria #${memoriaTask.task.id})`,
          memoriaTask.task.title,
          memoriaTask.task.details?.trim() ? `\n${memoriaTask.task.details.trim()}` : "",
        ].filter(Boolean).join("\n")
      : "";
    const adHocPrompt = [restriction, taskPrompt, userPrompt].filter(Boolean).join("\n\n");

    // ── template 起動経路 ─────────────────────────────────────
    // body.template (call_name) があれば delegation テンプレから起動する。
    //   - provider / model / 既定 cwd はテンプレから採用。
    //   - body.inject_prompt=true ならテンプレ prompt を render して自動注入 (= delegation
    //     invoke と同じ実体)。 false (既定) ならテンプレ prompt は使わず、body.prompt / Memoria
    //     task だけを startup inject する provider+model の素のセッション。
    // loopback 信頼境界に乗るため bearer token は不要 (他 /v1/admin/* と同様)。
    const templateName = typeof body.template === "string" ? body.template.trim() : "";
    if (templateName) {
      const tpl = await deps.delegation.findTemplateByCallName(templateName);
      if (!tpl) return c.json({ error: `unknown template: ${templateName}` }, 404);
      if (!tpl.is_active) return c.json({ error: `template inactive: ${templateName}` }, 400);
      const injectPrompt = body.inject_prompt === true;
      const tplArgs = isPlainObject(body.args) ? (body.args as Record<string, unknown>) : {};
      const runtimeOptions = {
        ...parseRuntimeOptions(tpl.runtime_options_json),
        ...(isPlainObject(body.options) ? (body.options as Record<string, unknown>) : {}),
        ...(requestedTeamId ? { team: requestedTeamId } : {}),
      };
      const cwdOverride = projectCwd ?? explicitCwd ?? teamCwd ?? undefined;

      if (injectPrompt) {
        // prompt 注入あり = delegation invoke 本体に委譲 (render + prompt file + env + run 記録 + --model)。
        const result = await deps.delegationService.invoke({
          call_name: tpl.call_name,
          args: tplArgs,
          cwd: cwdOverride,
          branch: requestedBranch,
          worktree: typeof requestedWorktree === "boolean" ? requestedWorktree : undefined,
          // 上で決めた起点 (持ち主と確かめた要求だけ self)。相談はこの経路を通らない (projectless_consult_scope_fixed)。
          origin: launchOrigin.origin,
          triggered_by: "web-spawn",
          ...(isModelTier(body.model_tier) ? { model_tier: body.model_tier } : {}),
          spawn: true,
          options: runtimeOptions,
          overrides: {
            ...(typeof body.model === "string" && body.model.trim() ? { model: body.model.trim() } : {}),
            ...(typeof body.reasoning_effort === "string" && body.reasoning_effort.trim()
              ? { reasoning_effort: body.reasoning_effort.trim() }
              : {}),
          },
          extra_prompt: adHocPrompt || undefined,
          project: projectName || null,
          subsidiary_id: subsidiaryId,
          department_id: requestedDepartmentId,
          requester_discord_user_id: requesterDiscordUserId,
          source_discord_guild_id: sourceDiscordGuildId,
          source_discord_channel_id: sourceDiscordChannelId,
          memoria_task_id: memoriaTask.task?.id ?? null,
          memoria_task_title: memoriaTask.task?.title ?? null,
        });
        if (!result.ok) return c.json({ error: result.error, detail: result.details }, 400);
        if (result.run.status === "spawn_failed") {
          return c.json({
            error: result.run.error ?? "delegation spawn failed",
            run_id: result.run.id,
          }, 502);
        }
        return c.json({
          ok: true,
          pid: result.spawn_pid,
          command: result.spawn_command,
          run_id: result.run.id,
          injected_prompt: true,
          project: projectName || null,
          cwd: result.spawn_cwd,
          branch: result.spawn_branch,
          worktree_path: result.spawn_worktree_path,
          worktree_created: result.spawn_worktree_created,
          worktree_state: result.spawn_worktree_state,
        });
      }

      // テンプレ prompt 注入なし = provider + model だけ採用した素のセッション。
      // Memoria task の本文と、呼び出し元が渡した prompt (Session forum の投稿等) は
      // 初回指示として別途注入する — /spawn の provider 経路 (adHocPrompt) と同じ形。
      // prompt が無ければ従来どおり (restriction 単独では注入しない)。
      // cwd: caller override → テンプレ default_cwd の `${var}` を args で展開 (auto-model の
      // ヒント用に resolveDelegationSpawn より先に解決)。展開後が空 / 未解決 (`${` 残存) なら
      // undefined にして spawnDefaultCwd に委ねる。
      let tplCwd: string | undefined = cwdOverride;
      if (!tplCwd && tpl.default_cwd) {
        const expanded = substituteVars(tpl.default_cwd, tplArgs).trim();
        // seed の本社パスを、この PC の workspace root へ読み替える (seed-cwd-rebase.ts)。
        tplCwd = (expanded && !expanded.includes("${"))
          ? rebaseSeedCwd(expanded, deps.adminState.getWorkspaceRoots(), existsSync)
          : undefined;
      }
      // dialog で承認された body.model をテンプレ既定より優先する。
      let modelInput = typeof body.model === "string" && body.model.trim() ? body.model.trim() : tpl.model;
      if (tpl.target_provider === "gemma4-12" && (modelInput ?? "").trim().toLowerCase() === "auto") {
        modelInput = GEMMA4_12_DEFAULT_MODEL;
      }
      // Satelles には相談の閉じ込めが無いので、閉じ込めた相談はターミナルの codex で起動する。
      const launchProvider = forumLaunchProvider({ targetProvider: tpl.target_provider, consultConfined: false });
      // テンプレの役割名 (astra / sol 等) を role map でモデル ID へ (委託経路と同じ、 MRM-TPL-01)。
      // 役割名のまま `--model astra` で起動すると Codex が model_not_found で止まる。
      const roleResolution = resolveTemplateModel({ provider: launchProvider, model: modelInput, roles: await currentModelRoles(deps) });
      if (!roleResolution.ok) return c.json({ error: roleResolution.error }, 400);
      // 論理 provider (gemma4-12 等) → 実 spawn に解決 (delegation invoke と同じ写像)。
      const spawn = resolveDelegationSpawn(launchProvider, roleResolution.model);
      const effectiveRuntimeOptions = resolveEffectiveDelegationRuntimeOptions(
        launchProvider,
        runtimeOptions,
        spawn.effectiveModel,
      );
      const runtimeArgs = resolveDelegationRuntimeArgs(launchProvider, effectiveRuntimeOptions);
      const spawnArgs = [...spawn.args, ...runtimeArgs];
      const startupText = [userPrompt ? restriction : "", taskPrompt, userPrompt]
        .filter(Boolean)
        .join("\n\n");
      const startupPromptPath = startupText
        ? await deps.delegationService.writeAdHocPrompt(startupText)
        : null;
      const spawnCwd = await resolveSpawnCwd(tplCwd, deps.adminState.getWorkspaceRoot());
      const spawnTarget = await prepareSpawnTarget({
        cwd: spawnCwd,
        branch: requestedBranch,
        worktree: requestedWorktree,
      });
      if (!spawnTarget.ok) return c.json({ error: spawnTarget.error }, 400);
      // SessionStart can arrive immediately after wt.exe launch. Record the resolved
      // branch before spawn so Cc never loses the caller's requested branch.
      const spawnId = randomUUID();
      recordPendingDelegationSpawn({
        cwd: spawnTarget.cwd,
        spawnId,
        branch: spawnTarget.branch,
        emoji: tpl.emoji ?? null,
        callName: tpl.call_name,
        subsidiaryId,
        project: projectName || null,
        requesterDiscordUserId,
        startupInjectText: startupText || null,
        sourceDiscordGuildId,
        sourceDiscordChannelId,
        goalAndGo: goalAndGoEnabled(runtimeOptions),
        teamId: requestedTeamId,
        departmentId: requestedDepartmentId,
        memoriaTaskId: memoriaTask.task?.id ?? null,
        memoriaTaskTitle: memoriaTask.task?.title ?? null,
        launchOrigin: launchOrigin.origin,
      });
      const result = await sessionSpawn({
        provider: spawn.provider,
        origin: launchOrigin.origin,
        mode,
        args: spawnArgs.length > 0 ? spawnArgs : undefined,
        cwd: spawnTarget.cwd,
        cwdProvided: Boolean(tplCwd?.trim()),
        title: `tpl:${tpl.call_name}`,
        // gemma4-12 の LICTOR_LOCAL_MODEL 等、 spawn 解決由来の env を渡す。
        env: {
          ...(spawn.env ?? {}),
          ...resolveDelegationRuntimeEnv(launchProvider, effectiveRuntimeOptions, spawn.effectiveModel),
          ...(requestedTeamId ? { CONCORDIA_TEAM_ID: requestedTeamId } : {}),
          ...interactiveSpawnEnvironment(spawn.provider, startupPromptPath, { launchArgument: true }),
        },
        spawnId,
        forumSessionHostAccess: forumSessionHostAccess({
          targetProvider: spawn.provider,
          forumTag: tpl.forum_tag,
          consultConfined: false,
        }),
      });
      if (!result.ok) {
        forgetPendingDelegationSpawnBySpawnId(spawnId);
        return c.json({ error: result.error }, 400);
      }
      return c.json({
        ok: true,
        pid: result.pid,
        command: result.command,
        injected_prompt: Boolean(startupText),
        project: projectName || null,
        cwd: spawnTarget.cwd ?? null,
        branch: spawnTarget.branch,
        worktree_path: spawnTarget.worktree_path,
        worktree_created: spawnTarget.worktree_created,
      });
    }

    // ── 従来経路: provider 直接指定 ───────────────────────────
    const provider = (body.provider as string) ?? "claude";
    if (!isSpawnProvider(provider)) {
      return c.json(
        { error: `unknown provider: ${provider} (valid: ${SPAWN_PROVIDERS.join(", ")})` },
        400,
      );
    }
    // model 指定 → resolveDelegationSpawn で `--model` 引数 / LICTOR_LOCAL_MODEL env に解決。
    const modelInput = typeof body.model === "string" && body.model.trim() ? body.model.trim() : undefined;
    // 役割名 (astra 等) の直接指定もモデル ID へ解決する (MRM-TPL-01)。 明示 ID はそのまま通る。
    const directRole = resolveTemplateModel({ provider, model: modelInput, roles: await currentModelRoles(deps) });
    if (!directRole.ok) return c.json({ error: directRole.error }, 400);
    const resolved = resolveDelegationSpawn(provider, directRole.model);
    const directOptions = isPlainObject(body.options) ? (body.options as Record<string, unknown>) : {};
    const effectiveDirectOptions = resolveEffectiveDelegationRuntimeOptions(
      provider,
      directOptions,
      resolved.effectiveModel,
    );
    const runtimeArgs = resolveDelegationRuntimeArgs(provider, effectiveDirectOptions);
    const userArgs = Array.isArray(body.args)
      ? (body.args as unknown[]).filter((x): x is string => typeof x === "string")
      : [];
    const directPrompt = adHocPrompt;
    const spawnEnv: Record<string, string> = {
      ...resolved.env,
      ...resolveDelegationRuntimeEnv(provider, effectiveDirectOptions, resolved.effectiveModel),
      ...(requestedTeamId ? { CONCORDIA_TEAM_ID: requestedTeamId } : {}),
      ...interactiveSpawnEnvironment(
        resolved.provider,
        directPrompt ? await deps.delegationService.writeAdHocPrompt(directPrompt) : null,
        { launchArgument: true },
      ),
    };
    const directCwd = projectCwd
      ?? explicitCwd
      ?? teamCwd
      ?? await resolveAgentHomeCwd(provider, body.cwd, deps.adminState.getWorkspaceRoot());
    const directTarget = await prepareSpawnTarget({
      cwd: directCwd,
      branch: requestedBranch,
      worktree: requestedWorktree,
    });
    if (!directTarget.ok) return c.json({ error: directTarget.error }, 400);
    // provider 直指定でも呼び出し側 (forum spawn のモデル選択等) が絵文字を渡せる。
    // session channel / forum スレッド名の delegation_emoji になる (2026-09-03 neco 指示:
    // モデル名に対応した絵文字でリネームされない)。 テンプレ経路の tpl.emoji と同じ扱い。
    const directEmoji = readSpawnEmoji(body.emoji);
    const spawnId = randomUUID();
    recordPendingDelegationSpawn({
      cwd: directTarget.cwd,
      spawnId,
      branch: directTarget.branch,
      emoji: directEmoji,
      callName: "spawn",
      subsidiaryId,
      project: projectName || null,
      requesterDiscordUserId,
      startupInjectText: directPrompt || null,
      sourceDiscordGuildId,
      sourceDiscordChannelId,
      goalAndGo: goalAndGoEnabled(effectiveDirectOptions),
      testSurfaceId,
      teamId: requestedTeamId,
      departmentId: requestedDepartmentId,
      memoriaTaskId: memoriaTask.task?.id ?? null,
      memoriaTaskTitle: memoriaTask.task?.title ?? null,
      launchOrigin: launchOrigin.origin,
    });
    const result = await sessionSpawn({
      provider: resolved.provider,
      origin: launchOrigin.origin,
      mode,
      args: [...resolved.args, ...runtimeArgs, ...userArgs],
      cwd: directTarget.cwd,
      cwdProvided:
        Boolean(projectCwd?.trim()) ||
        Boolean(teamCwd?.trim()) ||
        (typeof body.cwd === "string" && body.cwd.trim().length > 0),
      title: typeof body.title === "string" ? body.title : undefined,
      env: Object.keys(spawnEnv).length > 0 ? spawnEnv : undefined,
      spawnId,
    });
    if (!result.ok) {
      forgetPendingDelegationSpawnBySpawnId(spawnId);
      return c.json({ error: result.error }, 400);
    }
    return c.json({
      ok: true,
      pid: result.pid,
      command: result.command,
      injected_prompt: !!directPrompt,
      project: projectName || null,
      cwd: directTarget.cwd ?? null,
      branch: directTarget.branch,
      worktree_path: directTarget.worktree_path,
      worktree_created: directTarget.worktree_created,
    });
  });

  // 管理 API: spawn の既定値を UI に晒す.
  // body.cwd を省略したときに実際に使われる path と、 platform_supported を返す.
  app.get("/v1/admin/spawn-defaults", (c) => {
    return c.json({
      // 実際に spawn で使われる既定 cwd = プライマリ workspace ルート (実行時解決)。
      default_cwd: resolveCastraDefaultCwd(deps.adminState.getWorkspaceRoot()),
      platform_supported: isInteractiveSpawnPlatformSupported(),
    });
  });

  // 管理 API: 既存 lictor-wrapped セッションを kill.
  // 1. session row から metadata.lictor_pid を取得
  // 2. session を ended に遷移 + end event append (stopped_by: admin)
  // 3. session-end フローを確定し、report 生成 / 独白投稿を非同期で予約
  // 4. durable control queue へ停止ジョブを登録する。
  //    taskkill / signal は別プロセスの control-worker が実行する。
  app.post("/v1/admin/stop-session/:id", async (c) => {
    const stopped = await stopWrappedSession(wrappedSessionStopDeps, c.req.param("id"), {
      stoppedBy: "admin",
      source: "admin-stop-session",
    });
    if (!stopped.ok) return c.json({ error: stopped.error }, stopped.status);
    return c.json({
      ok: true,
      status: "queued",
      pid: stopped.pid,
      agent_client_pid: stopped.agentClientPid,
      job_id: stopped.jobId,
      agent_client_job_id: stopped.agentClientJobId,
      // report / 独白は claude -p を 2 回叩くので非同期生成に回した。 この応答時点では
      // まだ出来ていないため、 false (=生成されなかった) と偽らず "queued" を返す。
      // 完成した report は GET /v1/reports/:id で読める。
      report_status: "queued",
      // 旧クライアント向けの応答時点スナップショット。非同期化後は常に false。
      report_generated: false,
      monologue_posted: false,
    }, 202);
  });

  // ── 管理 API: 孤児プロセス回収 (reaper) ─────────────────────────────
  // GET  /v1/admin/orphans : dry-run。 終了/消滅 session に紐付かない Lictor/agent-client の一覧。
  // POST /v1/admin/reap    : 回収実行 (kill)。 body {dry_run?: boolean, min_age_sec?: number}。
  app.get("/v1/admin/orphans", async (c) => {
    const r = await reapOrphans({ repo: deps.repo, controlJobs: deps.controlJobs }, {
      dryRun: true,
      minAgeSec: deps.config.reaperMinAgeSec,
      lostGraceSec: deps.config.reaperLostGraceSec,
      sessionEndGraceSec: deps.adminState.getReaperSessionEndGraceSec(),
    });
    return c.json({
      scanned: r.scanned,
      lost_sessions: r.lost.candidates,
      expired_session_ends: r.expiredSessionEnds.candidates,
      orphans: r.orphans,
    });
  });
  app.post("/v1/admin/reap", async (c) => {
    const body = (await c.req.json().catch(() => ({}))) as { dry_run?: boolean; min_age_sec?: number };
    const minAgeSec =
      typeof body.min_age_sec === "number" && body.min_age_sec >= 0
        ? body.min_age_sec
        : deps.config.reaperMinAgeSec;
    const r = await reapOrphans(
      { repo: deps.repo, controlJobs: deps.controlJobs },
      {
        dryRun: body.dry_run === true,
        minAgeSec,
        lostGraceSec: deps.config.reaperLostGraceSec,
        sessionEndGraceSec: deps.adminState.getReaperSessionEndGraceSec(),
      },
    );
    return c.json({
      scanned: r.scanned,
      orphans: r.orphans.length,
      lost_sessions: r.lost.candidates.length,
      expired_session_ends: r.expiredSessionEnds.candidates.length,
      expired_session_ends_stopped: r.expiredSessionEnds.stopped.length,
      queued: r.queued.length,
      killed: r.lost.killed.length,
      failed: r.failed.length + r.lost.failed.length,
      detail: r,
    });
  });

  // ── 管理 API: ワークスペース整理 (ws-cleanup) ───────────────────────
  // GET  /v1/admin/ws-cleanup : dry-run。 各リポの worktree prune / main ff 更新 /
  //   マージ済みブランチ削除の「予定」と、 ユーザ判断に委ねる保留事項を出す (無変更)。
  // POST /v1/admin/ws-cleanup : 実行。 body {apply?: boolean(既定 true), fetch?: boolean,
  //   delete_merged_remote_gone?: boolean}。 安全アクションのみ自動、 未マージ/作業中は保留出力。
  app.get("/v1/admin/ws-cleanup", async (c) => {
    const r = await runWsCleanup(deps.adminState.getWorkspaceRoots(), deps.repo, { apply: false });
    return c.json(r);
  });
  app.post("/v1/admin/ws-cleanup", async (c) => {
    const body = (await c.req.json().catch(() => ({}))) as {
      apply?: boolean;
      fetch?: boolean;
      delete_merged_remote_gone?: boolean;
    };
    const r = await runWsCleanup(deps.adminState.getWorkspaceRoots(), deps.repo, {
      apply: body.apply !== false,
      fetch: body.fetch !== false,
      deleteMergedRemoteGone: body.delete_merged_remote_gone !== false,
    });
    return c.json(r);
  });

  // ── 管理 API: 3 つの runtime toggle ─────────────────────────────────
  // schema_meta 永続化 + AdminState 経由で dispatcher / rule engine / proposer
  // が次の tick から反映する. 再起動不要. Web UI (/rules ページ) からも操作可.

  app.get("/v1/admin/rules-enabled", (c) => {
    return c.json({ enabled: deps.adminState.getRulesEnabled() });
  });
  app.put("/v1/admin/rules-enabled", async (c) => {
    const body = await c.req.json().catch(() => null);
    if (!body || typeof body.enabled !== "boolean") {
      return c.json({ error: "body.enabled (boolean) required" }, 400);
    }
    await deps.adminState.setRulesEnabled(body.enabled);
    return c.json({ enabled: deps.adminState.getRulesEnabled() });
  });

  // レビュー発火 (セッション終了時の local PR 自動提出) の安全弁。 既定 ON で、
  // 購読側が毎回 live 評価するので即時反映。 spec/feature/revisor-local-pr-submission.md §2
  app.get("/v1/admin/revisor-auto-submit", (c) => {
    return c.json({ enabled: deps.adminState.getRevisorAutoSubmitEnabled() });
  });
  app.put("/v1/admin/revisor-auto-submit", async (c) => {
    const body = await c.req.json().catch(() => null);
    if (!body || typeof body.enabled !== "boolean") {
      return c.json({ error: "body.enabled (boolean) required" }, 400);
    }
    await deps.adminState.setRevisorAutoSubmitEnabled(body.enabled);
    return c.json({ enabled: deps.adminState.getRevisorAutoSubmitEnabled() });
  });

  // 委託 run watchdog。 watchdog の tick が毎回 live 評価するので
  // 即時反映。 spec/tasks/2026-08-08-delegation-run-watchdog.md
  app.get("/v1/admin/delegation-watchdog", (c) => {
    return c.json({
      enabled: deps.adminState.getDelegationWatchdogEnabled(),
      idle_sec: deps.adminState.getDelegationWatchdogIdleSec(),
      max_nudges: deps.adminState.getDelegationWatchdogMaxNudges(),
      unstarted_sec: deps.adminState.getDelegationWatchdogUnstartedSec(),
    });
  });
  app.put("/v1/admin/delegation-watchdog", async (c) => {
    const body = await c.req.json().catch(() => null) as
      | { enabled?: unknown; idle_sec?: unknown; max_nudges?: unknown; unstarted_sec?: unknown }
      | null;
    if (!body) return c.json({ error: "json body required" }, 400);
    try {
      if (body.enabled !== undefined) {
        if (typeof body.enabled !== "boolean") return c.json({ error: "enabled must be a boolean" }, 400);
        await deps.adminState.setDelegationWatchdogEnabled(body.enabled);
      }
      if (body.idle_sec !== undefined) {
        if (typeof body.idle_sec !== "number") return c.json({ error: "idle_sec must be a number" }, 400);
        await deps.adminState.setDelegationWatchdogIdleSec(body.idle_sec);
      }
      if (body.max_nudges !== undefined) {
        if (typeof body.max_nudges !== "number") return c.json({ error: "max_nudges must be a number" }, 400);
        await deps.adminState.setDelegationWatchdogMaxNudges(body.max_nudges);
      }
      if (body.unstarted_sec !== undefined) {
        if (typeof body.unstarted_sec !== "number") return c.json({ error: "unstarted_sec must be a number" }, 400);
        await deps.adminState.setDelegationWatchdogUnstartedSec(body.unstarted_sec);
      }
    } catch (error) {
      return c.json({ error: error instanceof Error ? error.message : String(error) }, 400);
    }
    return c.json({
      enabled: deps.adminState.getDelegationWatchdogEnabled(),
      idle_sec: deps.adminState.getDelegationWatchdogIdleSec(),
      max_nudges: deps.adminState.getDelegationWatchdogMaxNudges(),
      unstarted_sec: deps.adminState.getDelegationWatchdogUnstartedSec(),
    });
  });

  // ワークスペースルート / GitHub Organization (schema_meta 永続化、 設定 GUI から編集)。
  // 変更は次の Discord/Slack bot start (= restart) で実効値として反映される。
  app.get("/v1/admin/workspace-root", (c) => {
    return c.json({ workspace_root: deps.adminState.getWorkspaceRoot() });
  });
  app.put("/v1/admin/workspace-root", async (c) => {
    const body = await c.req.json().catch(() => null);
    if (!body || typeof body.workspace_root !== "string") {
      return c.json({ error: "body.workspace_root (string) required" }, 400);
    }
    await deps.adminState.setWorkspaceRoot(body.workspace_root);
    return c.json({ workspace_root: deps.adminState.getWorkspaceRoot() });
  });

  // 複数ワークスペースルート (走査対象の全ルート)。 先頭がプライマリ。
  app.get("/v1/admin/workspace-roots", (c) => {
    return c.json({ workspace_roots: deps.adminState.getWorkspaceRoots() });
  });
  app.put("/v1/admin/workspace-roots", async (c) => {
    const body = await c.req.json().catch(() => null);
    if (!body || !Array.isArray(body.workspace_roots) || body.workspace_roots.some((v: unknown) => typeof v !== "string")) {
      return c.json({ error: "body.workspace_roots (string[]) required" }, 400);
    }
    await deps.adminState.setWorkspaceRoots(body.workspace_roots as string[]);
    return c.json({ workspace_roots: deps.adminState.getWorkspaceRoots() });
  });

  // コスト予算 (日次トークン上限)。 0 = 無効。 当日消費 / block 判定も併せて返す。
  app.get("/v1/admin/github-org", (c) => {
    return c.json({ github_org: deps.adminState.getGithubOrg() });
  });
  app.put("/v1/admin/github-org", async (c) => {
    const body = await c.req.json().catch(() => null);
    if (!body || typeof body.github_org !== "string") {
      return c.json({ error: "body.github_org (string) required" }, 400);
    }
    await deps.adminState.setGithubOrg(body.github_org);
    return c.json({ github_org: deps.adminState.getGithubOrg() });
  });

  // リアクションワークフロー安全弁 (ON/OFF)。 runner が毎回 live 評価するので即時反映。
  // Lictor 起動設定 (mode + dev/prod パス)。 spawn の launcher 解決に使う。 即時反映。
  app.get("/v1/admin/lictor", (c) => {
    return c.json({
      lictor_mode: deps.adminState.getLictorMode(),
      lictor_dev_path: deps.adminState.getLictorDevPath(),
      lictor_prod_exe: deps.adminState.getLictorProdExe(),
    });
  });
  app.put("/v1/admin/lictor", async (c) => {
    const body = await c.req.json().catch(() => null);
    if (!body || typeof body !== "object") return c.json({ error: "json body required" }, 400);
    try {
      if (typeof body.lictor_mode === "string") await deps.adminState.setLictorMode(body.lictor_mode);
      if (typeof body.lictor_dev_path === "string") await deps.adminState.setLictorDevPath(body.lictor_dev_path);
      if (typeof body.lictor_prod_exe === "string") await deps.adminState.setLictorProdExe(body.lictor_prod_exe);
    } catch (err) {
      return c.json({ error: (err as Error).message }, 400);
    }
    return c.json({
      lictor_mode: deps.adminState.getLictorMode(),
      lictor_dev_path: deps.adminState.getLictorDevPath(),
      lictor_prod_exe: deps.adminState.getLictorProdExe(),
    });
  });

  // ワークフロー個別有効化フラグ
  // (workflow.task / test / reaction / review / daily / morning / cost / github)。
  // 既存 workflow は既定 ON、外部入力を受ける github は既定 OFF。値は都度解決なので再起動不要。
  // spec/feature/workflow-toggles-and-permission-noise.md — W1
  // spec/feature/github-issue-workflow.md — 契約
  app.get("/v1/admin/workflows", (c) => {
    return c.json({ workflows: deps.adminState.workflows.snapshot() });
  });
  app.put("/v1/admin/workflows/:key", async (c) => {
    const key = c.req.param("key");
    if (!isWorkflowKey(key)) {
      return c.json({ error: `unknown workflow: ${key} (valid: ${WORKFLOW_KEYS.join(", ")})` }, 404);
    }
    const body = await c.req.json().catch(() => null) as { enabled?: unknown } | null;
    if (!body || typeof body.enabled !== "boolean") {
      return c.json({ error: "body.enabled (boolean) required" }, 400);
    }
    await deps.adminState.setWorkflowEnabled(key, body.enabled);
    return c.json({ workflow: key, ...deps.adminState.workflows.state(key) });
  });

  app.get("/v1/admin/state", (c) => {
    return c.json(deps.adminState.snapshot());
  });
  app.put("/v1/admin/harness-strong-impl-models", async (c) => {
    const body = await c.req.json().catch(() => null) as { models?: unknown } | null;
    if (!body || !Array.isArray(body.models) || body.models.some((model) => typeof model !== "string")) {
      return c.json({ error: "models_must_be_string_array" }, 400);
    }
    await deps.adminState.setHarnessStrongImplModels(body.models as string[]);
    return c.json({ models: deps.adminState.getHarnessStrongImplModels() });
  });
  app.put("/v1/admin/mention-user-id", async (c) => {
    const body = await c.req.json().catch(() => null) as { user_id?: unknown } | null;
    if (!body || (body.user_id !== null && typeof body.user_id !== "string")) return c.json({ error: "invalid_user_id" }, 400);
    await deps.adminState.setMentionUserId(body.user_id as string | null);
    return c.json({ user_id: deps.adminState.getMentionUserId() });
  });

  // 内部 cron (src/scheduler/cron-jobs.ts) が起動する call_name を WebUI から切り替える。
  // override は schema_meta 永続化 (AdminState) なので再起動不要・次回発火から反映される。
  // cron-jobs.ts の既定値自体は変えない (override 未設定時のフォールバック)。
  function serializeCronJob(job: CronJobDefinition) {
    return {
      name: job.name,
      cron: job.cron,
      default_call_name: job.call_name,
      call_name: deps.adminState.getCronJobOverride(job.name) ?? job.call_name,
      ...serializeCronJobAgent(job, deps.adminState),
    };
  }
  registerCronJobAgentRoutes(app, { jobs: CRON_JOBS, settings: deps.adminState });
  app.get("/v1/admin/cron-jobs", (c) => {
    return c.json({ jobs: CRON_JOBS.map(serializeCronJob) });
  });
  app.put("/v1/admin/cron-jobs/:name", async (c) => {
    const name = c.req.param("name");
    const job = CRON_JOBS.find((j) => j.name === name);
    if (!job) return c.json({ error: `unknown cron job: ${name}` }, 404);
    const body = await c.req.json().catch(() => null) as { call_name?: unknown } | null;
    if (!body || (body.call_name !== null && typeof body.call_name !== "string")) {
      return c.json({ error: "body.call_name (string or null) required" }, 400);
    }
    const callName = body.call_name as string | null;
    if (callName !== null) {
      const tpl = await deps.delegation.findTemplateByCallName(callName);
      if (!tpl) return c.json({ error: `unknown call_name: ${callName}` }, 404);
      if (!tpl.is_active) return c.json({ error: `template is inactive: ${callName}` }, 400);
    }
    await deps.adminState.setCronJobOverride(name, callName);
    return c.json({ job: serializeCronJob(job) });
  });

  // 管理 API: 新コード反映用の self-restart.
  // loopback (127.0.0.1) でしか上がってない前提で、 追加認証は付けない.
  // test 時は CONCORDIA_RESTART_DRY_RUN=1 で restart 副作用を skip.
  //
  // dev:backend / Excubitor 管理の標準形は `node --watch` 配下で動く。 watch 配下で
  // 旧実装のように `npm run dev:backend` を detached spawn すると、 旧 watch supervisor
  // が生き残ったまま新ツリーが立ち **supervisor が二重化** する。 以後ファイル変更の
  // たびに旧側の watch も子を再起動し、 port 11111 を取り合って EADDRINUSE クラッシュ
  // ループになる (2026-07-02 障害の根本原因)。
  // → watch 配下では新ツリーを作らず、 entry ファイルの mtime を touch して watcher
  //   自身に再起動させる (supervisor ツリーは 1 本のまま)。
  // watch 検出は Node watch 子プロセスの実測シグナル 2 点 (IPC channel が付く +
  // WATCH_REPORT_DEPENDENCIES が入る) の AND。 どちらも watch 以外では現れない。
  app.post("/v1/admin/restart", async (c) => {
    if (process.env.CONCORDIA_RESTART_DRY_RUN === "1") {
      return c.json({ ok: true, dry_run: true });
    }
    const underWatch =
      typeof process.send === "function" && process.env.WATCH_REPORT_DEPENDENCIES !== undefined;
    if (underWatch) {
      const entry = resolve(process.argv[1] ?? "");
      // fail-fast: entry が実在しなければ touch では再起動できない (§9)。
      if (!entry || !(await access(entry).then(() => true, () => false))) {
        return c.json({ ok: false, error: `restart entry not found: ${entry || "(empty argv[1])"}` }, 500);
      }
      // レスポンスを先に返してから touch する (watcher は touch 直後に SIGTERM してくる)。
      // この時点で HTTP 応答は既に返却済みなので utimes 失敗を呼び出し元へ直接
      // エラー応答で返すことはできない。 だが黙って握り潰すと「再起動を要求したのに
      // 実際には touch が失敗して watcher が再起動しない」 サイレント故障になる
      // (継続レビュー指摘)。 reportError で errors チャンネルへ明示的に報告し、
      // 少なくとも観測可能にする (§6 無言のフォールバック禁止)。
      setTimeout(() => {
        const now = new Date();
        // watcher 再起動と競合して ENOENT/EPERM になりうる; 次の restart 要求で再試行可。
        void utimes(entry, now, now).catch((err: unknown) => {
          const msg = `watch-mode restart touch failed entry=${entry}: ${(err as Error).message}`;
          restartLog.error(msg);
          reportError("api/backend-restart", msg, { entry });
        });
      }, 100);
      return c.json({ ok: true, message: "restarting (watch-mode: entry touched, watcher restarts in-place)" });
    }
    // 非 watch (node dist/server.js 等): 従来通り detach spawn → 自分は exit(0)。
    // supervisor がいないのでツリー二重化は起きない。
    setTimeout(() => {
      startDetachedBackendRestart({
        cwd: process.cwd(),
        log: { error: (message) => restartLog.error(message) },
      });
    }, 100);
    return c.json({ ok: true, message: "restarting (child spawning, parent will exit in ~300ms)" });
  });

}

function isModelTier(value: unknown): value is ModelTier {
  return typeof value === "string" && (MODEL_TIERS as readonly string[]).includes(value);
}

function isPlainObject(x: unknown): x is Record<string, unknown> {
  return !!x && typeof x === "object" && !Array.isArray(x);
}

/**
 * `/spawn` の `memoria_task_id` を実タスクへ解決する。
 *
 * 不正な id は 400 で弾く (打ち間違いを黙って無視すると、タスク連携が付いていない
 * ことに気づけない)。 一方 Memoria への到達失敗は spawn を止めない — 起動できない
 * 方が損失が大きいので、タスク連携だけを諦めて null を返す。
 */
async function resolveSpawnMemoriaTask(
  deps: { memoria?: { getTask?: (id: number) => Promise<MemoriaTask | null> } },
  raw: unknown,
): Promise<{ task: MemoriaTask | null; error?: string }> {
  if (raw === undefined || raw === null || raw === "") return { task: null };
  const id = Number(raw);
  if (!Number.isInteger(id) || id <= 0) return { task: null, error: `invalid memoria_task_id: ${String(raw)}` };
  const getTask = deps.memoria?.getTask;
  if (!getTask) return { task: null };
  try {
    const task = await getTask.call(deps.memoria, id);
    if (!task) return { task: null, error: `memoria task not found: ${id}` };
    if (task.status === "done") return { task: null, error: `memoria task already completed: ${id}` };
    return { task };
  } catch (error) {
    spawnMemoriaLog.warn(
      { task_id: id, err: (error as Error).message },
      "memoria task lookup failed; spawning without task link",
    );
    return { task: null };
  }
}
