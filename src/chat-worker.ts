/**
 * Standalone Discord/Slack relay.
 *
 * Interactive acknowledgement and read-model rendering stay in this process.
 * The backend WS is asynchronous event input only; SQLite WAL is the read-model boundary.
 */
import { chatWorkerInternalActorTokenWarning, setOutboundInternalActorToken, takeInternalActorTokenFromEnv } from "./shared/internal-actor-token.js";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { WebSocket } from "ws";
import { loadConfig, isLoopbackHost } from "./shared/config.js";
import { createChildLogger } from "./shared/logger.js";
import { personalContractDelegationGate } from "./personal-contract/launch-origin.js";
import { openDbPort, closeDb, localSqlite } from "./db/index.js";
import { DelegationTemplatePromptRepo } from "./db/delegation-template-prompt-repo.js";
import { SessionsRepo } from "./db/sessions-repo.js";
import { ProjectCodesRepo } from "./db/project-codes-repo.js";
import { createContextLinkResolver } from "./control/inject-context-links.js";
import { allowDelegationDomainPreamble } from "./control/delegation-context-eligibility.js";
import { ChatRepo } from "./db/chat-repo.js";
import { TasksRepo } from "./db/tasks-repo.js";
import { SessionTaskRecordsRepo } from "./db/session-task-records-repo.js";
import { PrRecordsRepo } from "./db/pr-records-repo.js";
import { DelegationRepo } from "./db/delegation-repo.js";
import { DelegationService } from "./delegation/service.js";
import { createRoleMapSource } from "./model-catalog/role-map-source.js";
import { collectDelegationModelQuota } from "./delegation/model-tier-usage.js";
import { collectAgyClaudeRemainingPct } from "./delegation/opus-agy-usage.js";
import { InjectManualsRepo } from "./db/inject-manuals-repo.js";
import { MajorInjectRepo } from "./db/major-inject-repo.js";
import { MajorInjectEditor } from "./control/major-inject-editor.js";
import { DelegationEffortBlackbox } from "./delegation/effort-blackbox.js";
import { SubsidiaryRepo } from "./db/subsidiary-repo.js";
import { HarnessRulesRepo } from "./db/harness-rules-repo.js";
import { SubsidiaryBotManager } from "./subsidiary/manager.js";
import { AdminState } from "./admin/state.js";
import { createDiscordChatRelayFromStore } from "./discord-chat-relay/runtime.js";
import { SqliteLineTalkLinkStore } from "./line-webhook/talk-links.js";
import { PortSettingsStore } from "./admin/settings-store.js";
import { startKvConfigRefresh } from "./db/kv-config-table.js";
import { readFederationEnv } from "./federation/env.js";
import { resolveFederationSiteId } from "./federation/listener-settings.js";
import { resolveDiscordConfig } from "./discord/conn-config.js";
import { DEFAULT_DESK_CHANNEL_NAME } from "./discord/config.js";
import { startDiscordBot, type DiscordBotDeps, type DiscordBotHandle } from "./discord/bot.js";
import { createRemoteSessionInject } from "./discord/remote-session-inject.js";
import { DiscordGatewayPool } from "./discord/gateway-pool.js";
import { startSlackBot, type SlackBotDeps } from "./slack/bot.js";
import { makeChatReadModel } from "./api/chat-read-models.js";
import { EscalationRepo } from "./db/escalation-repo.js";
import { initReactionWorkflow } from "./platform/reaction-workflow-loader.js";
import type { WorkflowAction } from "./platform/reaction-workflow.js";
import { createDependencyReadinessChecker } from "./operations/dependency-readiness.js";
import { runClaude } from "./rules/claude-runner.js";
import { sealSeparateAccountKeys } from "./rules/separate-account-key.js";
import { buildKnowledgeSearchRuntime } from "./knowledge-search/runtime.js";
import { repinSession } from "./control/repin-session.js";
import { resolveAgentHomeCwd, setWorkspaceRootsResolver } from "./control/spawner.js";
import { makeDiscordConfigRepo, makeDiscordPendingQuestionsRepo, makeDiscordSessionChannelsRepo } from "./db/discord-repo.js";
import { makeSlackConfigRepo } from "./db/slack-config-repo.js";
import { resolveSlackConfig } from "./slack/config.js";
import { loadSecretBox } from "./shared/secret-box.js";
import { eventBus } from "./events.js";
import { adoptProcessCredentials } from "./db/process-credentials.js";
import { startProcessKvs } from "./kvs/process-kvs.js";
import { eventFromWsFrame, parseWsFrame } from "./shared/event-schema.js";
import { StaffRepo } from "./db/staff-repo.js";
import { createPowerShellRuntime } from "./powershell/runtime.js";
import { isStaffCapabilityAllowed } from "./staff/capability-authorization.js";
import { bindInputAuthority, isOwnerBy, ownerIdsOf } from "./staff/owner-principal.js";
import { loadOwnerPrincipal } from "./staff/owner-principal-env.js";
import { loadHeldInputTtlMs } from "./conversation-hold/held-input-ttl-env.js";
import { readSessionAccount } from "./conversation-hold/hold-policy.js";
import { getReactionWorkflowReadiness } from "./shared/reaction-workflow-readiness.js";
import { readChatWorkerLease, startChatWorkerLease } from "./bootstrap/chat.js";
import { ChatMutationOutboxRepo } from "./db/chat-mutation-outbox-repo.js";
import { installChatMutationOutbox } from "./platform/chat-mutation-outbox.js";
import { ExcubitorClient } from "./excubitor/client.js";
import { ActioTransport } from "./taskflow/actio-transport.js";
import { listActioCategories } from "./taskflow/actio-categories.js";
import { createRevisorTestWorkflowClient } from "./pr/revisor-test-workflow-client.js";
import { makeRevisorConfigRepo } from "./db/revisor-config-repo.js";
import { resolveRevisorWorkflowToken } from "./pr/revisor-config.js";
import { createRevisorClient } from "./pr/revisor-client.js";
import { TeamsRepo } from "./db/teams-repo.js";
import { DepartmentsRepo } from "./db/departments-repo.js";
import { parseTeamSettings } from "./api/teams.js";

const log = createChildLogger("chat-worker");
const RECONNECT_MS = 3_000;
const RECONCILE_INTERVAL_MS = 5 * 60 * 1000;

interface WsBridge { stop(): void }

function loadDotEnv(file: string): void {
  if (!existsSync(file)) return;
  for (const raw of readFileSync(file, "utf8").split(/\r?\n/)) {
    const line = raw.trim();
    if (!line || line.startsWith("#")) continue;
    const eq = line.indexOf("=");
    if (eq < 0) continue;
    const key = line.slice(0, eq).trim();
    let value = line.slice(eq + 1).trim();
    if ((value.startsWith('"') && value.endsWith('"')) || (value.startsWith("'") && value.endsWith("'"))) {
      value = value.slice(1, -1);
    }
    if (process.env[key] === undefined) process.env[key] = value;
  }
}

export function startChatWorkerWsBridge(wsUrl: string, onOpen?: () => void): WsBridge {
  let stopped = false;
  let ws: WebSocket | null = null;
  let retry: ReturnType<typeof setTimeout> | null = null;
  const connect = (): void => {
    if (stopped) return;
    ws = new WebSocket(wsUrl);
    ws.on("open", () => {
      log.info(`connected to backend ws ${wsUrl}`);
      onOpen?.();
    });
    ws.on("message", (raw) => {
      try {
        const parsed = parseWsFrame(JSON.parse(raw.toString()));
        if (!parsed.ok) {
          log.warn(`ws event rejected reason=${parsed.reason} type=${parsed.type ?? "-"}`);
          return;
        }
        if (parsed.frame.type === "hello") return;
        // 本体から受けたイベントは、 このプロセスの購読側にだけ渡す (KVS の中継へ戻さない。 src/events.ts)。
        eventBus.emitLocal(eventFromWsFrame(parsed.frame));
      } catch (error) {
        log.warn(`ws event parse failed: ${(error as Error).message}`);
      }
    });
    ws.on("close", () => {
      if (stopped) return;
      log.warn(`backend ws closed; reconnecting in ${RECONNECT_MS}ms`);
      retry = setTimeout(connect, RECONNECT_MS);
      retry.unref?.();
    });
    ws.on("error", (error) => log.warn(`backend ws error: ${(error as Error).message}`));
  };
  connect();
  return {
    stop() {
      stopped = true;
      if (retry) clearTimeout(retry);
      try { ws?.close(); } catch { /* best-effort */ }
    },
  };
}

async function main(): Promise<void> {
  loadDotEnv(join(process.cwd(), ".env"));
  // 別アカウントの API キーを env から外して手元に持つ (子プロセスへ引き継がせない。 .env の読み込み後に行う)。
  sealSeparateAccountKeys();
  // DB と KVS の資格情報も env から外して預かる (spec/design/db-port.md §16.2)。
  adoptProcessCredentials(process.env);
  // 内部トークン: Bot の adapter が Cc へ送る要求に付ける (env から取り出して消す。spec/feature/personal-contract-auto-stop.md)。
  // 自分では作らない: 本体が作る乱数とは一致しないので、無ければ行為者は本体で断られる。何が起きるかを起動ログに残す。
  const internalActorToken = takeInternalActorTokenFromEnv();
  setOutboundInternalActorToken(internalActorToken);
  const internalActorTokenWarning = chatWorkerInternalActorTokenWarning(internalActorToken);
  if (internalActorTokenWarning) log.warn(internalActorTokenWarning);
  process.env.CONCORDIA_CHAT_PROCESS_ROLE = "worker";
  const cfg = loadConfig();
  // KVS (使うときだけ): Codex の枠の写しだけを使う。 イベントは本体の WS から受けるので中継しない
  // (src/db/credential-distribution.ts)。
  const processKvs = await startProcessKvs({ code: "concordia-chat", bus: eventBus });
  // DB は口の上で開く (migration も口の上で当てる)。 意思決定の記録 (blackbox) は手元の SQLite に置く
  // (spec/design/db-port.md §15.5)。
  const dbPort = await openDbPort(cfg.dbPath);
  const db = localSqlite().database;
  const sessions = new SessionsRepo(dbPort);
  const chat = new ChatRepo(dbPort);
  const tasks = new TasksRepo(dbPort);
  const sessionTaskRecords = new SessionTaskRecordsRepo(dbPort);
  const prs = new PrRecordsRepo(dbPort);
  const discordConfig = makeDiscordConfigRepo(dbPort);
  // 設定の表 (schema_meta / discord_config / slack_config) は写しから同期で読む。 別のプロセスの書き込みは 5 秒おきに読み直す。
  const settingsStore = new PortSettingsStore(dbPort);
  await Promise.all([settingsStore.ready, discordConfig.ready]);
  const stopSettingsRefresh = startKvConfigRefresh(dbPort, undefined, (message) => log.warn(message));
  const existingLease = readChatWorkerLease(discordConfig);
  if (existingLease && existingLease.pid !== process.pid) {
    throw new Error(`chat-worker already active pid=${existingLease.pid}`);
  }
  const lease = await startChatWorkerLease(discordConfig);
  const slackConfig = makeSlackConfigRepo(dbPort);
  const secretBox = loadSecretBox({
    envValue: process.env.CONCORDIA_SECRET_KEY,
    keyFile: join(process.cwd(), "concordia.secret.key"),
  });
  // Revisor workflow token は本体と同じ DB (revisor_config) を読む。 env は読まない。
  const revisorConfigRepo = makeRevisorConfigRepo(dbPort);
  await revisorConfigRepo.ready;
  const resolveRevisorToken = () => resolveRevisorWorkflowToken(revisorConfigRepo, secretBox);
  const workspaceRoot = cfg.workspaceRoot || cfg.spawnDefaultCwd;
  const adminState = new AdminState(settingsStore, {
    workspaceRoot,
    workspaceRoots: cfg.workspaceRoots.length ? cfg.workspaceRoots : (workspaceRoot ? [workspaceRoot] : []),
    githubOrg: cfg.githubOrg,
    reactionWorkflowEnabled: process.env.CONCORDIA_REACTION_WORKFLOW === "1",
    lictorDevPath: workspaceRoot ? join(workspaceRoot, "Lictor") : "",
    reaperSessionEndGraceSec: cfg.reaperSessionEndGraceSec,
  }, secretBox, (message) => log.warn(message));
  setWorkspaceRootsResolver(() => adminState.getWorkspaceRoots());
  // 権限判定の正本 = 社員名簿。 chat-worker は本体と同じ DB を開くので同じ名簿を読む。
  const staffRepo = new StaffRepo(dbPort);
  // 持ち主 (owner principal) は env だけで決める。 設定画面・API・AI セッションからは変えない。
  // 未設定なら誰も持ち主にならず、 converse 以外の操作はすべて止まる (spec/setup/owner-principal.md)。
  const ownerPrincipal = loadOwnerPrincipal(process.env, log);
  const ownerInputAuthority = bindInputAuthority(ownerPrincipal);
  // 持ち主でない人の発言を保留する期間 (CONCORDIA_HELD_INPUT_TTL_HOURS、 既定 24 時間)。
  const heldInputTtlMs = loadHeldInputTtlMs(process.env, log);
  const reactionWorkflowReadiness = getReactionWorkflowReadiness({
    enabled: adminState.getReactionWorkflowEnabled(),
    discordAuthorizedCount: await staffRepo.countByCapability("discord", "merge_pr"),
    slackAuthorizedCount: await staffRepo.countByCapability("slack", "merge_pr"),
  });
  if (reactionWorkflowReadiness.issues.length > 0) {
    log.warn(
      {
        readiness: reactionWorkflowReadiness.status,
        issues: reactionWorkflowReadiness.issues,
        discord_user_count: reactionWorkflowReadiness.platforms.discord.authorized_user_count,
        slack_user_count: reactionWorkflowReadiness.platforms.slack.authorized_user_count,
      },
      "reaction-workflow is enabled but no staff member holds the firing capability",
    );
  }
  // workflow.reaction は購読・実行側で live gate する。外部実装は再有効化に備えて準備する。
  await initReactionWorkflow(workspaceRoot, log);

  const backendHost = isLoopbackHost(cfg.host) ? cfg.host : "127.0.0.1";
  const concordiaUrl = `http://${backendHost}:${cfg.port}`;
  const wsUrl = `ws://${backendHost}:${cfg.port}/ws`;
  const mutationOutbox = installChatMutationOutbox({
    baseUrl: concordiaUrl,
    repo: new ChatMutationOutboxRepo(dbPort),
    log,
  });
  const channels = makeDiscordSessionChannelsRepo(dbPort);
  const pendingQuestions = makeDiscordPendingQuestionsRepo(dbPort);
  const reconcileMissedSessions = async (): Promise<void> => {
    const known = new Set((await channels.listActive()).map((row) => row.session_id));
    for (const session of await sessions.listSessions({ status: "active" })) {
      if (known.has(session.id)) continue;
      eventBus.emit({
        type: "session.started",
        session_id: session.id,
        provider: session.provider,
        repo_path: session.repo_path,
        branch: session.branch,
        ts: Math.floor(Date.now() / 1000),
      });
    }
  };
  const runReconcile = (): void => {
    void reconcileMissedSessions().catch((error: unknown) =>
      log.warn({ err: (error as Error).message }, "missed session reconcile failed"));
  };
  const bridge = startChatWorkerWsBridge(wsUrl, () => {
    const timer = setTimeout(runReconcile, 10_000);
    timer.unref?.();
  });
  const reconcileTimer = setInterval(runReconcile, RECONCILE_INTERVAL_MS);
  reconcileTimer.unref?.();

  const delegationRepo = new DelegationRepo(dbPort);
  const injectManualsRepo = new InjectManualsRepo(dbPort);
  const majorInjectEditor = new MajorInjectEditor(new MajorInjectRepo(dbPort), injectManualsRepo, new DelegationTemplatePromptRepo(dbPort));
  // 上書きの写しを読んでからプロンプトを組み立てる (起動時の移し替えもここで済ませる)。 別のプロセスの編集は 15 秒おきに読み直す。
  await majorInjectEditor.ready;
  majorInjectEditor.startOverrideRefresh(15_000, (message) => log.warn(message));
  const federationSettings = settingsStore;
  const excubitor = new ExcubitorClient();
  const actioTransport = new ActioTransport(excubitor, () => undefined);
  const contextLinks = createContextLinkResolver(excubitor);
  const contextProjectCodes = new ProjectCodesRepo(dbPort);
  await contextProjectCodes.ready;
  contextProjectCodes.startRefresh(15_000, (message) => log.warn(message));
  const checkDependencies = createDependencyReadinessChecker({
    excubitor,
    hasRevisorWorkflowToken: () => Boolean(resolveRevisorToken()),
  });
  const subsidiaryRepo = new SubsidiaryRepo(dbPort);
  const harnessRepo = new HarnessRulesRepo(dbPort);
  const teamsRepo = new TeamsRepo(dbPort);
  const delegationService = new DelegationService({ refuseLaunch: personalContractDelegationGate,
    modelQuota: collectDelegationModelQuota,
    agyClaudeRemainingPct: () => collectAgyClaudeRemainingPct(),
    roleMap: createRoleMapSource(dbPort),
    repo: delegationRepo,
    injectManual: async (kind) => (await injectManualsRepo.get(kind))?.content ?? null,
    majorInject: majorInjectEditor.resolve,
    allowDomainPreamble: (parentSessionId, targetRepo) => allowDelegationDomainPreamble({
      sessions, projectCodes: contextProjectCodes, resolveLinks: contextLinks,
    }, parentSessionId, targetRepo),
    concordiaUrl,
    siteId: () => resolveFederationSiteId(
      federationSettings,
      readFederationEnv(process.env, { deferListenerPortValidation: true }),
    ),
    effortBlackbox: new DelegationEffortBlackbox(db, runClaude),
    teamRules: async (value) => {
      const team = await teamsRepo.findByIdOrSlug(value);
      return team ? {
        id: team.id,
        team: team.name,
        rules: team.rules_text,
        subsidiaryId: team.subsidiary_id,
        departmentId: team.department_id ?? null,
      } : null;
    },
    // 委託の department 指定を本体と同じく検証する (spec/feature/departments.md §5)。
    departments: new DepartmentsRepo(dbPort),
    teamPrRules: async (value) => {
      const team = await teamsRepo.findByIdOrSlug(value);
      return team ? parseTeamSettings(team).pr_rules ?? null : null;
    },
  });
  const readModel = makeChatReadModel({
    chatRepo: chat,
    sessionsRepo: sessions,
    sessionTaskRecordsRepo: sessionTaskRecords,
    tasksRepo: tasks,
    escalationsRepo: new EscalationRepo(dbPort),
    prRecordsRepo: prs,
    hasPendingQuestion: async (sessionId) => (await pendingQuestions.findLatestUnanswered(sessionId)) !== null,
    delegationRepo,
  });

  const discordGatewayPool = new DiscordGatewayPool();
  const discordDeps: DiscordBotDeps = {
    dbPort,
    projectCodes: contextProjectCodes,
    listAutoLoopCategories: () => listActioCategories(actioTransport),
    delegation: delegationRepo,
    readModel,
    chatRepo: chat,
    // 指定チャンネルの発言とお知らせをサービスへ中継し、 お知らせへの応答は LINE へ push する
    // (spec/feature/discord-chat-relay.md)。 子会社 runtime とも共有する。
    discordChatRelay: createDiscordChatRelayFromStore(adminState.store, { talkLinks: new SqliteLineTalkLinkStore(dbPort) }),
    sessionsRepo: sessions,
    gatewayPool: discordGatewayPool,
    revisorTestWorkflow: createRevisorTestWorkflowClient(
      excubitor,
      resolveRevisorToken,
    ),
    // resolver 必須。 以前ここだけ resolver 無しで env フォールバックに落ちており、
    // spawner が子から env を消すのと相まってチャット経由のマージが常に 401 だった。
    revisor: createRevisorClient(excubitor, resolveRevisorToken),
    listSubsidiaries: async () => (await subsidiaryRepo.list()).map((row) => ({
      id: row.id,
      name: row.display_name || row.name,
    })),
    concordiaUrl,
    workspaceRoot,
    resolveWorkspaceRoot: () => adminState.getWorkspaceRoot(),
    resolveWorkspaceRoots: () => adminState.getWorkspaceRoots(),
    resolveMentionUserId: () => adminState.getMentionUserId(),
    resolveWorkflowEnabled: (key) => adminState.isWorkflowEnabled(key),
    resolveReactionWorkflowEnabled: () =>
      adminState.isWorkflowEnabled("reaction") && adminState.getReactionWorkflowEnabled(),
    resolveReactionMappings: () => adminState.getReactionEmojiOverrides() as Record<string, WorkflowAction>,
    resolveReactionActionPolicies: () =>
      adminState.getReactionActionPolicies() as import("./platform/reaction-workflow-capability.js").WorkflowActionPolicies,
    isKnowledgeIntakeUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "discord", userId, "knowledge_intake"),
    isReactionWorkflowUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "discord", userId, "reaction_workflow"),
    // 発火は誰でもできる。 指示の中身が要求する権限だけをここで判定する。
    hasStaffCapability: (userId, capability) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "discord", userId, capability),
    isLaunchUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "discord", userId, "session_spawn"),
    // ツールの許可・AI の質問への回答は持ち主だけ。 持ち主でない人の起動は持ち主へ依頼として DM する。
    isOwnerUser: (userId) => isOwnerBy(ownerInputAuthority, "discord", userId),
    ownerUserIds: () => ownerIdsOf(ownerPrincipal, "discord"),
    // セッションへの発言: 持ち主は渡す・許可した相手は別アカウントのセッションだけ・他は保留 (conversation-hold.md)。
    inputAuthority: ownerInputAuthority,
    heldInputTtlMs,
    isSessionEndUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "discord", userId, "session_end"),
    isKillSwitchUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "discord", userId, "kill_switch"),
    checkDependencies,
    runHeadless: runClaude,
    // `/powershell` と 👈 🙏 (本社の指定された実行者だけ。 powershell-runner.md)。
    powerShell: createPowerShellRuntime({
      db: dbPort,
      inputAuthority: ownerInputAuthority,
      workspaceRoot: () => adminState.getWorkspaceRoot(),
      log: createChildLogger("powershell"),
    }),
    repinSession: (sessionId) => repinSession(sessions, sessionId),
    teamDiscussionImageInput: true,
    resolveConfig: () => resolveDiscordConfig(discordConfig, secretBox),
    emitSessionInject: createRemoteSessionInject(concordiaUrl, log),
  };
  const slackDeps: SlackBotDeps = {
    dbPort,
    // ナレッジ検索は検索だけ (OKF タグの付与は Cc 本体が進める)。
    knowledgeSearch: buildKnowledgeSearchRuntime({ db: dbPort, runner: (prompt, opts) => runClaude(prompt, opts), log: { warn: (m) => log.warn(m) } }),
    readModel,
    slackConfigRepo: slackConfig,
    concordiaUrl,
    workspaceRoot,
    resolveWorkspaceRoot: () => adminState.getWorkspaceRoot(),
    resolveWorkspaceRoots: () => adminState.getWorkspaceRoots(),
    resolveReactionWorkflowEnabled: () =>
      adminState.isWorkflowEnabled("reaction") && adminState.getReactionWorkflowEnabled(),
    resolveReactionMappings: () => adminState.getReactionEmojiOverrides() as Record<string, WorkflowAction>,
    resolveReactionActionPolicies: () =>
      adminState.getReactionActionPolicies() as import("./platform/reaction-workflow-capability.js").WorkflowActionPolicies,
    isKnowledgeIntakeUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "slack", userId, "knowledge_intake"),
    isReactionWorkflowUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "slack", userId, "reaction_workflow"),
    // 発火は誰でもできる。 指示の中身が要求する権限だけをここで判定する。
    hasStaffCapability: (userId, capability) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "slack", userId, capability),
    isLaunchUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "slack", userId, "session_spawn"),
    // ツールの許可・AI の質問への回答は持ち主だけ。 持ち主でない人の起動は持ち主へ依頼として DM する。
    isOwnerUser: (userId) => isOwnerBy(ownerInputAuthority, "slack", userId),
    ownerUserIds: () => ownerIdsOf(ownerPrincipal, "slack"),
    inputAuthority: ownerInputAuthority,
    heldInputTtlMs,
    sessionAccount: async (sessionId) => readSessionAccount((await sessions.findSession(sessionId))?.metadata),
    isSessionEndUserAllowed: (userId) =>
      isStaffCapabilityAllowed(ownerInputAuthority, "slack", userId, "session_end"),
    runHeadless: runClaude,
    resolveConfig: () => resolveSlackConfig(slackConfig, secretBox),
  };
  const subsidiaryManager = new SubsidiaryBotManager({
    subsidiaryRepo,
    harnessRepo,
    delegationRepo,
    delegationService,
    headOfficeDiscord: () => resolveDiscordConfig(discordConfig, secretBox),
    runClaude,
    baseDiscordDeps: () => {
      // PowerShell の実行は本社 Bot だけ。
      const { resolveConfig: _config, subsidiary: _subsidiary, onRuntimeState: _state, powerShell: _powerShell, ...base } = discordDeps;
      return base;
    },
    startBot: (deps) => startDiscordBot(deps as DiscordBotDeps),
  });
  const desks = await subsidiaryRepo.listEnabledDesks();
  const desk = desks[0];
  const deskRuntime: DiscordBotDeps["desk"] = desk ? (() => {
    const processor = subsidiaryManager.processorFor(desk.id);
    return {
      id: desk.id,
      channelName: desk.display_name?.trim() || DEFAULT_DESK_CHANNEL_NAME,
      channelId: desk.channel_id,
      process: processor.process,
      isLocked: processor.isLocked,
      onChannelResolved: (channelId: string) => subsidiaryRepo.update(desk.id, { channel_id: channelId }),
    };
  })() : undefined;

  let discordBot: DiscordBotHandle | null = null;
  let slackBot: Awaited<ReturnType<typeof startSlackBot>> | null = null;
  let shutdownPromise: Promise<void> | null = null;
  const shutdown = (): Promise<void> => {
    if (shutdownPromise) return shutdownPromise;
    shutdownPromise = (async () => {
      clearInterval(reconcileTimer);
      await mutationOutbox.stop();
      bridge.stop();
      await subsidiaryManager.stopAll().catch(() => {});
      if (discordBot) await discordBot.stop().catch(() => {});
      if (slackBot) await slackBot.stop().catch(() => {});
      stopSettingsRefresh();
      await lease.stop();
      await processKvs.stop();
      closeDb();
    })();
    return shutdownPromise;
  };
  let exitRequested = false;
  const requestExit = (code: number): void => {
    if (exitRequested) return;
    exitRequested = true;
    void shutdown()
      .catch((error) => log.error({ err: error }, "chat worker shutdown failed"))
      .finally(() => process.exit(code));
  };
  process.once("SIGINT", () => requestExit(0));
  process.once("SIGTERM", () => requestExit(0));
  void lease.lost.then((reason) => {
    log.error({ reason }, "chat worker lease lost; stopping relays");
    requestExit(1);
  });

  const continueInitialization = async (stage: string): Promise<boolean> => {
    if (!exitRequested && lease.owns()) return true;
    // shutdown() may already have run while this relay was still starting, in which case it
    // saw a null handle. Stop whatever finished afterwards so no relay outlives the lease.
    await shutdown();
    if (discordBot) { await discordBot.stop().catch(() => {}); discordBot = null; }
    if (slackBot) { await slackBot.stop().catch(() => {}); slackBot = null; }
    await subsidiaryManager.stopAll().catch(() => {});
    if (exitRequested) return false;
    throw new Error(`chat worker lease lost ${stage}`);
  };

  if (!await continueInitialization("during initialization")) return;
  discordBot = await startDiscordBot({ ...discordDeps, desk: deskRuntime });
  if (!await continueInitialization("while Discord relay was starting")) return;
  slackBot = await startSlackBot(slackDeps);
  if (!await continueInitialization("while Slack relay was starting")) return;
  await subsidiaryManager.startAll();
  if (!await continueInitialization("while subsidiary relays were starting")) return;
  log.info("chat worker started (SQLite read-model; async WS events)");
}

main().catch((error) => {
  log.error({ err: error }, "chat worker failed");
  process.exit(1);
});
