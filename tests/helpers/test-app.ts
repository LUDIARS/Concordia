/**
 * buildApp ベースの API テスト用ファクトリ.
 *
 * これまで各 API テストが ~30 行の repos + buildApp セットアップを逐語コピーし、
 * しかも AppDeps の必須 dep (prs / delegation / modelCatalog 等) を
 * 渡し漏れていた。本 helper は AppDeps を完全に満たした app を 1 行で組み、
 * 副作用 (spawn token / delegation prompt のリポ直下書き込み) を tmpdir に隔離し、
 * 生成リソースを cleanup レジストリ経由で必ず解放する。
 */

import { HarnessAuditRepo } from "../../src/db/harness-audit-repo.js";
import type Database from "better-sqlite3";
import { join } from "node:path";
import { buildApp, type AppDeps } from "../../src/app.js";
import { AdminState } from "../../src/admin/state.js";
import { ChatRepo } from "../../src/db/chat-repo.js";
import { ControlJobsRepo } from "../../src/db/control-jobs-repo.js";
import { CostOneShotCallsRepo } from "../../src/db/cost-one-shot-calls-repo.js";
import { CostLimitSamplesRepo } from "../../src/db/cost-limit-samples-repo.js";
import { CostUsageSamplesRepo } from "../../src/db/cost-usage-samples-repo.js";
import { DayReportsRepo } from "../../src/db/day-reports-repo.js";
import { DelegationRepo } from "../../src/db/delegation-repo.js";
import {
  makeDiscordConfigRepo,
  makeDiscordPendingQuestionsRepo,
  makeDiscordSessionChannelsRepo,
} from "../../src/db/discord-repo.js";
import { InjectManualsRepo } from "../../src/db/inject-manuals-repo.js";
import { StaffRepo } from "../../src/db/staff-repo.js";
import { seedInjectManuals } from "../../src/control/inject-manual-seed.js";
import { ModelCatalogRepo } from "../../src/db/model-catalog-repo.js";
import { PrRecordsRepo } from "../../src/db/pr-records-repo.js";
import { ProjectCodesRepo } from "../../src/db/project-codes-repo.js";
import { ProcessesRepo } from "../../src/db/processes-repo.js";
import { RulesRepo } from "../../src/db/rules-repo.js";
import { SessionTaskRecordsRepo } from "../../src/db/session-task-records-repo.js";
import { SessionsRepo } from "../../src/db/sessions-repo.js";
import { SkillsRepo } from "../../src/db/skills-repo.js";
import { StatsRepo } from "../../src/db/stats-repo.js";
import { SubsidiaryRepo } from "../../src/db/subsidiary-repo.js";
import { TasksRepo } from "../../src/db/tasks-repo.js";
import { TeamsRepo } from "../../src/db/teams-repo.js";
import { DepartmentsRepo } from "../../src/db/departments-repo.js";
import { DepartmentService } from "../../src/departments/service.js";
import { UseCasesRepo } from "../../src/db/use-cases-repo.js";
import { UseCaseCorrectionsRepo } from "../../src/db/use-case-corrections-repo.js";
import { RequesterProfilesRepo } from "../../src/db/requester-profiles-repo.js";
import { ConsultationIntakesRepo } from "../../src/db/consultation-intakes-repo.js";
import { UseCaseService } from "../../src/dialogue/use-case-service.js";
import { EscalationRepo } from "../../src/db/escalation-repo.js";
import { TranscriptLogsRepo } from "../../src/db/transcript-logs-repo.js";
import { SessionMessagesRepo } from "../../src/db/session-messages-repo.js";
import { SessionMessageReadsRepo } from "../../src/db/session-message-reads-repo.js";
import { SessionMessageService } from "../../src/messages/service.js";
import { WebPushRepo } from "../../src/db/web-push-repo.js";
import { DelegationService } from "../../src/delegation/service.js";
import { seedDelegationTemplates } from "../../src/delegation/seed.js";
import { ProcessManager } from "../../src/processes/manager.js";
import { WebPushService } from "../../src/push/service.js";
import { loadConfig, type ConcordiaConfig } from "../../src/shared/config.js";
import type { SpawnRequest } from "../../src/control/spawner.js";
import type { ConcordiaEvent } from "../../src/events.js";
import { TaskMdStore } from "../../src/taskflow/md-store.js";
import { TaskflowStateStore } from "../../src/taskflow/state-store.js";
import { CcTaskRepository } from "../../src/fallback-tasks/repository.js";
import { inboxItems } from "../../src/inbox/read-model.js";
import { registerCleanup } from "./cleanup.js";
import { ConsultationPublicationsRepo } from "../../src/db/consultation-publications-repo.js";
import { RequesterHmacKeyring } from "../../src/org-budget/requester-hmac.js";
import { makeTestDb, makeTestDir, testDbPort, testDiscordConfig, testSettingsStore } from "./db.js";
import type { DbPort } from "../../src/db/port/types.js";
import { ConsultBudget } from "../../src/consultation/api/consult-api-budget.js";
import { OrgBudgetSessionsRepo } from "../../src/db/org-budget-sessions-repo.js";
import { PortOrgBudgetStore } from "../../src/org-budget/port-org-budget-store.js";
import { ConsultRequesterBlocksRepo } from "../../src/db/consult-requester-blocks-repo.js";
import { ConsultIntakeVouchersRepo } from "../../src/db/consult-intake-repo.js";
import { OwnerTicketsRepo } from "../../src/db/owner-tickets-repo.js";
import { OwnerTicketService } from "../../src/personal-contract/owner-ticket-service.js";
import { LaunchProposalsRepository } from "../../src/launch-proposals/repository.js";
import { LaunchProposalsService } from "../../src/launch-proposals/service.js";
import { OwnerTicketLaunchAdapter } from "../../src/launch-proposals/owner-ticket-launch-adapter.js";
import type { ProposalLaunchPort } from "../../src/launch-proposals/launch-port.js";
import type { LaunchProposal } from "../../src/launch-proposals/proposal-domain.js";
import type { LaunchProposalSiteTargetPort } from "../../src/launch-proposals/site-target-port.js";
import { OwnerDeviceKeysRepository } from "../../src/owner-widget-entry/device-key-repo.js";
import { OwnerDeviceKeysService } from "../../src/owner-widget-entry/device-key-service.js";
import { OwnerEntryReceiptsRepository, type OwnerEntryReceiptsStore } from "../../src/owner-widget-entry/receipts-repo.js";
import type { TaskStore } from "../../src/taskflow/store.js";
import { createProjectResolver } from "../../src/projects/project-resolver.js";
import { writeFile } from "node:fs/promises";
import { randomUUID } from "node:crypto";
import { VendorUserIdKey } from "../../src/org-budget/vendor-user-id.js";

/** makeTestApp が既定で設定する管理トークン (src/admin/admin-actor.ts)。 */
export const TEST_ADMIN_TOKEN = "test-admin-token";
/** 管理操作 (設定・名簿の更新) の要求に付けるヘッダー。 */
export const TEST_ADMIN_HEADERS = { "x-concordia-admin-token": TEST_ADMIN_TOKEN } as const;
/** 内部トークン (Bot の adapter だけが持つ。行為者と discord:/slack: の出所を名乗るのに要る)。 */
export const TEST_INTERNAL_TOKEN = "test-internal-actor-token";
export const TEST_INTERNAL_HEADERS = { "x-concordia-internal-token": TEST_INTERNAL_TOKEN } as const;
/** 本人のリモート MCP が起動に付けるトークン (テスト用)。 */
export const TEST_REMOTE_CALLER_TOKEN = "test-remote-caller-token-0123456789abcdef";
export const TEST_TENDENTIA_CALLER_TOKEN = "test-tendentia-caller-token-0123456789abcdef";
export const TEST_REMOTE_CALLER_HEADERS = { "x-concordia-remote-caller": TEST_REMOTE_CALLER_TOKEN } as const;
/** 本人のウィジェットブリッジが付けるトークン (テスト用に実行時生成)。 */
export const TEST_WIDGET_CALLER_TOKEN = ["widget", "caller", "test", randomUUID().replace(/-/g, "")].join("-");
export const TEST_WIDGET_CALLER_HEADERS = { "x-concordia-widget-caller": TEST_WIDGET_CALLER_TOKEN } as const;
/** 本人の端末印トークン (テスト用に実行時生成)。 */
export const TEST_OWNER_STAMP_TOKEN = ["owner", "stamp", "test", randomUUID().replace(/-/g, "")].join("-");
export const TEST_OWNER_STAMP_HEADERS = { "x-concordia-owner-stamp": TEST_OWNER_STAMP_TOKEN } as const;

export interface TestAppOptions {
  /** 管理トークン。 省略時は TEST_ADMIN_TOKEN、 null で未設定 (fail-closed) を再現する。 */
  adminActorToken?: string | null;
  /** 内部トークン。 省略時は TEST_INTERNAL_TOKEN、 null で未設定 (行為者を受けない) を再現する。 */
  internalActorToken?: string | null;
  /** リモート呼び出し元トークン (`/v1/admin/spawn-session`・`/v1/remote-owner-entry/*`)。 省略時は TEST_REMOTE_CALLER_TOKEN、 null で未設定を再現する。 */
  remoteCallerToken?: string | null;
  /** ウィジェット呼び出し元トークン。 省略時は TEST_WIDGET_CALLER_TOKEN、 null で未設定を再現する。 */
  widgetCallerToken?: string | null;
  /** 本人の端末印トークン。 省略時は TEST_OWNER_STAMP_TOKEN、 null で未設定を再現する。 */
  ownerStampToken?: string | null;
  /** 持ち主の判定器 (起動の起点の判定に使う)。 省略時は持ち主なし。 */
  inputAuthority?: import("../../src/staff/owner-principal.js").InputAuthorityResolver;
  /** 事前に seed 済みの DB を共有する場合に指定 (省略時は makeTestDb)。 */
  db?: Database.Database;
  /** loadConfig({}) ベースの config への上書き。 */
  config?: Partial<ConcordiaConfig>;
  /** Kept for older tests; dispatcher fanout was removed. */
  rng?: () => number;
  delegationSpawn?: (req: SpawnRequest) => { ok: true; pid: number | null; command: string[] } | { ok: false; error: string };
  /** 委託の seed cwd を読み替える workspace root (seed-cwd-rebase.ts)。 省略時は読み替えない。 */
  delegationWorkspaceRoots?: string[];
  sessionSpawn?: (req: SpawnRequest) => { ok: true; pid: number | null; command: string[] } | { ok: false; error: string };
  /** 子会社のプロジェクトを持たない相談の作業ディレクトリの置き場所 (tech-consultation.md §6)。 */
  consultWorkspaceRoot?: string;
  /** API で動かす相談の fetch と結び付けの待ち時間 (相談の結合テストで API を呼ばないため)。 */
  consultApi?: AppDeps["consultApi"];
  /**
   * 組織キー予算の口。 省くと consultApi があるとき、 この DB の口の PortOrgBudgetStore (テスト用の固定の鍵) で作る。
   * null なら渡さない (相談 API は起動しない)。 上限はテストが OrgBudgetConfigRepo で入れる。
   */
  orgBudget?: ConsultBudget | null;
  chatRoutes?: boolean;
  costRoutes?: boolean;
  costOverviewSource?: "live" | "samples";
  /** dist が src より古い状態を再現する (既定 false)。 */
  buildStale?: boolean;
  /** 公開ホストの SSO ゲート。 未指定なら公開ホストは無い。 */
  webSso?: AppDeps["webSso"];
  assignTeamRole?: AppDeps["assignTeamRole"];
  assignTeamRoleByTag?: AppDeps["assignTeamRoleByTag"];
  /** LINE webhook の転送先。 未指定なら受け口は常に 404。 */
  lineWebhook?: AppDeps["lineWebhook"];
  /** リポ担当エージェント (spec/feature/session-auto-succession.md §3)。 未指定なら配線しない。 */
  repoAgents?: AppDeps["repoAgents"];
  /** 本人の券サービス。 未指定ならテスト DB の port で生成する。 */
  ownerTickets?: OwnerTicketService;
  /** 起動の提案サービス (または単一の起動口)。 未指定ならテスト DB の port + OwnerTicketLaunchAdapter で生成する。 */
  launchProposals?: LaunchProposalsService;
  proposalLaunchPort?: ProposalLaunchPort;
  proposalSiteTargetPort?: LaunchProposalSiteTargetPort;
  onProposalSettled?: () => Promise<void> | void;
  onProposalStatusChanged?: (proposal: LaunchProposal) => Promise<void> | void;
  /** 端末の鍵サービス。 未指定ならテスト DB の port で生成する。 */
  ownerDeviceKeys?: OwnerDeviceKeysService;
  /** 本人の入口べき等記録ストア。 未指定ならテスト DB の port で生成する。 */
  ownerEntryReceipts?: OwnerEntryReceiptsStore;
  /** Actio タスクストア差し替え (テスト用)。 */
  taskStore?: TaskStore;
  /** 指令ブリッジの受け口 (値または { port, launchProposals } を受けるファクトリ)。 未指定なら配線しない。 */
  agentInstructions?:
    | AppDeps["agentInstructions"]
    | ((ctx: { port: DbPort; launchProposals: LaunchProposalsService }) => AppDeps["agentInstructions"]);
}

export interface TestAppEnv {
  /** db と同じ接続の非同期の口 (口へ移した repo が使う)。 */
  port: DbPort;
  app: ReturnType<typeof buildApp>;
  db: Database.Database;
  repo: SessionsRepo;
  controlJobs: ControlJobsRepo;
  tasks: TasksRepo;
  escalations: EscalationRepo;
  chat: ChatRepo;
  skills: SkillsRepo;
  rules: RulesRepo;
  dayReports: DayReportsRepo;
  processes: ProcessesRepo;
  stats: StatsRepo;
  prs: PrRecordsRepo;
  sessionTaskRecords: SessionTaskRecordsRepo;
  transcriptLogs: TranscriptLogsRepo;
  sessionMessages: SessionMessagesRepo;
  sessionMessageReads: SessionMessageReadsRepo;
  projectSessionEvent: (event: ConcordiaEvent) => Promise<void>;
  pendingQuestions: ReturnType<typeof makeDiscordPendingQuestionsRepo>;
  discordChannels: ReturnType<typeof makeDiscordSessionChannelsRepo>;
  discordConfig: ReturnType<typeof makeDiscordConfigRepo>;
  delegation: DelegationRepo;
  delegationService: DelegationService;
  modelCatalog: ModelCatalogRepo;
  injectManuals: InjectManualsRepo;
  staff: StaffRepo;
  subsidiary: SubsidiaryRepo;
  teams: TeamsRepo;
  departments: DepartmentsRepo;
  departmentService: DepartmentService;
  useCases: UseCasesRepo;
  useCaseService: UseCaseService;
  useCaseCorrections: UseCaseCorrectionsRepo;
  requesterProfiles: RequesterProfilesRepo;
  consultationIntakes: ConsultationIntakesRepo;
  adminState: AdminState;
  projectCodes: ProjectCodesRepo;
  taskflowState: TaskflowStateStore;
  processManager: ProcessManager;
  config: ConcordiaConfig;
  logsDir: string;
  ownerTicketsRepo: OwnerTicketsRepo;
  ownerTickets: OwnerTicketService;
  launchProposalsRepo: LaunchProposalsRepository;
  launchProposals: LaunchProposalsService;
  ownerDeviceKeysRepo: OwnerDeviceKeysRepository;
  ownerDeviceKeys: OwnerDeviceKeysService;
  ownerEntryReceipts: OwnerEntryReceiptsStore;
}

export async function makeTestApp(opts: TestAppOptions = {}): Promise<TestAppEnv> {
  const db = opts.db ?? makeTestDb();
  // 口へ移した repo は同じ接続の口を使う (spec/design/db-port.md)。
  const port = testDbPort(db);
  const repo = new SessionsRepo(testDbPort(db));
  const controlJobs = new ControlJobsRepo(port);
  const tasks = new TasksRepo(testDbPort(db));
  const escalations = new EscalationRepo(testDbPort(db));
  const chat = new ChatRepo(port);
  const skills = new SkillsRepo(testDbPort(db));
  const rules = new RulesRepo(testDbPort(db));
  const dayReports = new DayReportsRepo(testDbPort(db));
  const processes = new ProcessesRepo(testDbPort(db));
  const stats = new StatsRepo(testDbPort(db));
  const prs = new PrRecordsRepo(testDbPort(db));
  const projectCodes = new ProjectCodesRepo(testDbPort(db));
  const sessionTaskRecords = new SessionTaskRecordsRepo(testDbPort(db));
  const transcriptLogs = new TranscriptLogsRepo(testDbPort(db));
  registerCleanup(() => transcriptLogs.close());
  const sessionMessages = new SessionMessagesRepo(testDbPort(db));
  const sessionMessageReads = new SessionMessageReadsRepo(testDbPort(db));
  const adminState = new AdminState(await testSettingsStore(db));
  const sessionMessageService = new SessionMessageService({
    repo: sessionMessages,
    isThinkingEnabled: () => adminState.getThinkingMessagesEnabled(),
  });
  // 本番と同じく、 セッションごとの待ち行列に積む。
  const projectSessionEvent = (event: ConcordiaEvent): Promise<void> => sessionMessageService.enqueue(event);
  const webPush = new WebPushRepo(testDbPort(db));
  const webPushService = await WebPushService.create(webPush);
  const pendingQuestions = makeDiscordPendingQuestionsRepo(testDbPort(db));
  const discordChannels = makeDiscordSessionChannelsRepo(testDbPort(db));
  const discordConfig = await testDiscordConfig(db);
  const costSamples = new CostUsageSamplesRepo(port);
  const costLimitSamples = new CostLimitSamplesRepo(port);
  const costOneShots = new CostOneShotCallsRepo(port);
  const delegation = new DelegationRepo(port);
  await seedDelegationTemplates(delegation);
  const modelCatalog = new ModelCatalogRepo(testDbPort(db));
  const injectManuals = new InjectManualsRepo(testDbPort(db));
  await seedInjectManuals(injectManuals);
  const staff = new StaffRepo(port);
  const subsidiary = new SubsidiaryRepo(testDbPort(db));
  const teams = new TeamsRepo(port);
  const departments = new DepartmentsRepo(port);
  const useCases = new UseCasesRepo(testDbPort(db));
  const useCaseService = new UseCaseService({ repo: useCases });
  const useCaseCorrections = new UseCaseCorrectionsRepo(testDbPort(db));
  const requesterProfiles = new RequesterProfilesRepo(testDbPort(db));
  const consultationIntakes = new ConsultationIntakesRepo(testDbPort(db));
  const ownerTicketsRepo = new OwnerTicketsRepo(port);
  const ownerTickets = opts.ownerTickets ?? new OwnerTicketService(ownerTicketsRepo);
  const departmentService = new DepartmentService({
    repo: departments,
    useCases: { isAssignable: async (id) => (await useCases.find(id))?.archived_at === null },
    organizations: {
      exists: async (subsidiaryId) => await subsidiary.find(subsidiaryId) !== null,
      projects: (subsidiaryId) => subsidiary.listProjects(subsidiaryId),
    },
  });
  const taskflowState = new TaskflowStateStore(testDbPort(db));
  const fallbackTasks = new CcTaskRepository(testDbPort(db));
  // API テストは実ワークスペースを走査しない。空 root resolver で taskflow I/O を隔離する。
  const taskStore = opts.taskStore ?? new TaskMdStore(() => [], undefined, taskflowState);

  // 副作用の隔離: logsDir / spawn token / delegation prompt を全て tmpdir に向ける。
  const logsDir = makeTestDir("concordia-test-logs-");

  const launchProposalsRepo = new LaunchProposalsRepository(port);
  const proposalLaunchPort = opts.proposalLaunchPort ?? new OwnerTicketLaunchAdapter({
    ownerTickets,
    resolveProjectCwd: (project) => {
      const trimmed = project?.trim() || "";
      if (trimmed) {
        const byCode = projectCodes.findByCode(trimmed);
        if (byCode?.repo_path) return byCode.repo_path;
        const resolved = createProjectResolver(projectCodes.list()).targetFromText(trimmed);
        if (resolved?.cwd) return resolved.cwd;
      }
      return logsDir;
    },
    writePrompt: async (text) => {
      const promptPath = join(logsDir, `launch-proposal-${randomUUID()}.md`);
      await writeFile(promptPath, text, "utf8");
      return promptPath;
    },
    spawn: opts.sessionSpawn ?? (() => ({ ok: true, pid: null, command: [] })),
  });
  const launchProposals = opts.launchProposals ?? new LaunchProposalsService({
    store: launchProposalsRepo,
    launchPort: proposalLaunchPort,
    ...(opts.proposalSiteTargetPort ? { siteTargetPort: opts.proposalSiteTargetPort } : {}),
    ...(opts.onProposalSettled ? { onProposalSettled: opts.onProposalSettled } : {}),
    ...(opts.onProposalStatusChanged ? { onProposalStatusChanged: opts.onProposalStatusChanged } : {}),
  });
  const ownerDeviceKeysRepo = new OwnerDeviceKeysRepository(port);
  const ownerDeviceKeys = opts.ownerDeviceKeys ?? new OwnerDeviceKeysService({ store: ownerDeviceKeysRepo });
  const ownerEntryReceipts = opts.ownerEntryReceipts ?? new OwnerEntryReceiptsRepository(port);

  const delegationService = new DelegationService({ refuseLaunch: () => null,
    repo: delegation,
    promptsDir: join(logsDir, "delegation-prompts"),
    spawn: opts.delegationSpawn ?? (() => ({ ok: true, pid: null, command: [] })),
    ...(opts.delegationWorkspaceRoots ? { workspaceRoots: () => opts.delegationWorkspaceRoots ?? [] } : {}),
    teamRules: async (value) => {
      const team = await teams.findByIdOrSlug(value);
      return team ? {
        id: team.id,
        team: team.name,
        rules: team.rules_text,
        subsidiaryId: team.subsidiary_id,
        departmentId: team.department_id ?? null,
      } : null;
    },
    departments,
  });

  const processManager = new ProcessManager({ repo: processes, logsDir });
  const config: ConcordiaConfig = {
    ...loadConfig({}),
    ...opts.config,
  };

  const deps: AppDeps = {
    repo, controlJobs, tasks, escalations, chat, skills, rules, dayReports, processes, stats, prs,
    sessionTaskRecords, transcriptLogs, sessionMessages, sessionMessageReads, webPush, webPushService,
    projectSessionEvent,
    pendingQuestions, discordChannels, discordConfig, costSamples, costLimitSamples, costOneShots,
    delegation, delegationService, modelCatalog, injectManuals, projectCodes, adminState,
    staff, subsidiary, teams, departments, departmentService,
    useCases, useCaseService, useCaseCorrections, requesterProfiles, consultationIntakes,
    taskStore,
    taskflowState,
    fallbackTasks,
    sessionSpawn: opts.sessionSpawn,
    ...(opts.consultWorkspaceRoot ? { consultWorkspaceRoot: opts.consultWorkspaceRoot } : {}),
    // 相談 API は受付の控え・費用台帳をこの DB に置き、 相談の情報保護の判定が要る (無ければ起動しない)。
    ...(opts.consultApi ? { consultApi: {
      safetyClassify: async () => JSON.stringify({ decision: "allow", category: "none" }),
      ...opts.consultApi,
    }, consultIntakeVouchers: new ConsultIntakeVouchersRepo(port), harnessAudit: new HarnessAuditRepo(testDbPort(db)) } : {}),
    // 止めた依頼者の印は組織キー予算の鍵の HMAC で持つ (架空の鍵)。
    consultBlocks: new ConsultRequesterBlocksRepo(port, new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(32, 9) }])),
    ...(opts.orgBudget !== undefined
      ? { orgBudget: opts.orgBudget }
      : opts.consultApi ? { orgBudget: await testOrgBudget(port) } : {}),
    publishedConsultations: new ConsultationPublicationsRepo(testDbPort(db)),
    spawnTokenCwd: logsDir,
    onTaskflowCompleted: async () => {},
    costOverviewSource: opts.costOverviewSource,
    processManager,
    dailyScheduler: { stop: () => {}, runOnce: async () => {} },
    config,
    startedAt: new Date().toISOString(),
    buildStale: opts.buildStale ?? false,
    webSso: opts.webSso ?? null,
    assignTeamRole: opts.assignTeamRole,
    assignTeamRoleByTag: opts.assignTeamRoleByTag,
    lineWebhook: opts.lineWebhook ?? null,
    ...(opts.agentInstructions !== undefined
      ? {
          agentInstructions: typeof opts.agentInstructions === "function"
            ? opts.agentInstructions({ port, launchProposals })
            : opts.agentInstructions,
        }
      : {}),
    repoAgents: opts.repoAgents,
    ownerTickets,
    launchProposals,
    ownerDeviceKeys,
    ownerEntryReceipts,
    inboxItems: () => inboxItems(testDbPort(db)),
    sweeperRunOnce: async () => {},
    adminActorToken: opts.adminActorToken === undefined ? TEST_ADMIN_TOKEN : opts.adminActorToken,
    inputAuthority: opts.inputAuthority,
    internalActorToken: opts.internalActorToken === undefined ? TEST_INTERNAL_TOKEN : opts.internalActorToken,
    tendentiaCallerToken: TEST_TENDENTIA_CALLER_TOKEN,
    remoteCallerToken: opts.remoteCallerToken === undefined ? TEST_REMOTE_CALLER_TOKEN : opts.remoteCallerToken,
    widgetCallerToken: opts.widgetCallerToken === undefined ? TEST_WIDGET_CALLER_TOKEN : opts.widgetCallerToken,
    ownerStampToken: opts.ownerStampToken === undefined ? TEST_OWNER_STAMP_TOKEN : opts.ownerStampToken,
    toolPath: "/abs/tools/concordia-hook.mjs",
    publicUrl: "http://127.0.0.1:11111",
    chatRoutes: opts.chatRoutes === false ? null : undefined,
    costRoutes: opts.costRoutes === false ? null : undefined,
  };

  const app = buildApp(deps);

  return {
    app,
    db, port, repo, controlJobs, tasks, escalations, chat, skills, rules, dayReports, processes, stats, prs,
    sessionTaskRecords, transcriptLogs, sessionMessages, sessionMessageReads, projectSessionEvent,
    pendingQuestions, discordChannels, discordConfig,
    delegation, delegationService, modelCatalog, injectManuals, adminState, projectCodes,
    staff, subsidiary, teams, departments, departmentService,
    useCases, useCaseService, useCaseCorrections, requesterProfiles, consultationIntakes,
    taskflowState,
    processManager, config, logsDir,
    ownerTicketsRepo,
    ownerTickets,
    launchProposalsRepo,
    launchProposals,
    ownerDeviceKeysRepo,
    ownerDeviceKeys,
    ownerEntryReceipts,
  };
}

/** テスト用の組織キー予算の口 (固定の鍵。 鍵の版を台帳に足しておく)。 */
async function testOrgBudget(port: DbPort): Promise<ConsultBudget> {
  const store = new PortOrgBudgetStore({ db: port, keyring: new RequesterHmacKeyring([{ version: 1, key: Buffer.alloc(32, 9) }]) });
  await store.syncKeyVersions(Date.now());
  return new ConsultBudget({ store, sessions: new OrgBudgetSessionsRepo(port), vendorUserIds: new VendorUserIdKey(Buffer.alloc(32, 12)), log: { warn: () => {} } });
}
