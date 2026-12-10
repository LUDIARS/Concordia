/** Standalone delegation workflow queue consumer. */
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { loadConfig } from "./shared/config.js";
import { createChildLogger } from "./shared/logger.js";
import { personalContractDelegationGate } from "./personal-contract/launch-origin.js";
import { openDbPort, closeDb, localSqlite } from "./db/index.js";
import { DelegationTemplatePromptRepo } from "./db/delegation-template-prompt-repo.js";
import { SessionsRepo } from "./db/sessions-repo.js";
import { ProjectCodesRepo } from "./db/project-codes-repo.js";
import { ExcubitorClient } from "./excubitor/client.js";
import { createContextLinkResolver } from "./control/inject-context-links.js";
import { allowDelegationDomainPreamble } from "./control/delegation-context-eligibility.js";
import { DelegationRepo } from "./db/delegation-repo.js";
import { DelegationService } from "./delegation/service.js";
import { createRoleMapSource } from "./model-catalog/role-map-source.js";
import { collectDelegationModelQuota } from "./delegation/model-tier-usage.js";
import { collectAgyClaudeRemainingPct } from "./delegation/opus-agy-usage.js";
import { DelegationEffortBlackbox } from "./delegation/effort-blackbox.js";
import { InjectManualsRepo } from "./db/inject-manuals-repo.js";
import { MajorInjectRepo } from "./db/major-inject-repo.js";
import { MajorInjectEditor } from "./control/major-inject-editor.js";
import { runClaude } from "./rules/claude-runner.js";
import { DelegationQueue } from "./delegation/queue.js";
import { AdminState } from "./admin/state.js";
import { PortSettingsStore } from "./admin/settings-store.js";
import { startKvConfigRefresh } from "./db/kv-config-table.js";
import { readFederationEnv } from "./federation/env.js";
import { resolveFederationSiteId } from "./federation/listener-settings.js";
import { makeDiscordConfigRepo } from "./db/discord-repo.js";
import { setConcordiaAddress, setLictorLauncherResolver, setWorkspaceRootsResolver } from "./control/spawner.js";
import { resolveLictorLauncher } from "./control/lictor-launcher.js";
import { readWorkflowWorkerLease, startWorkflowWorkerLease } from "./bootstrap/workflow.js";
import { loadSecretBox } from "./shared/secret-box.js";
import { sealSeparateAccountKeys } from "./rules/separate-account-key.js";
import { adoptProcessCredentials } from "./db/process-credentials.js";
import { startProcessKvs } from "./kvs/process-kvs.js";
import { eventBus } from "./events.js";

const log = createChildLogger("workflow-worker");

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

async function main(): Promise<void> {
  loadDotEnv(join(process.cwd(), ".env"));
  // 別アカウントの API キーを env から外して手元に持つ (子プロセスへ引き継がせない。 .env の読み込み後に行う)。
  sealSeparateAccountKeys();
  // DB と KVS の資格情報を env から外して預かる (子プロセスへ引き継がせない。 spec/design/db-port.md §16.2)。
  adoptProcessCredentials(process.env);
  const cfg = loadConfig();
  // KVS (使うときだけ): 委託の run の変化などを本体へ中継し、 Codex の枠の写しを使う (src/db/credential-distribution.ts)。
  const processKvs = await startProcessKvs({ code: "concordia-workflow", bus: eventBus });
  // DB は口の上で開く (migration も口の上で当てる)。 意思決定の記録 (blackbox) は手元の SQLite に置く
  // (spec/design/db-port.md §15.5)。
  const dbPort = await openDbPort(cfg.dbPath);
  const db = localSqlite().database;
  const sessions = new SessionsRepo(dbPort);
  const projectCodes = new ProjectCodesRepo(dbPort);
  await projectCodes.ready;
  projectCodes.startRefresh(15_000, (message) => log.warn(message));
  const contextLinks = createContextLinkResolver(new ExcubitorClient());
  const delegationRepo = new DelegationRepo(dbPort);
  // 設定の表は写しから同期で読む。 別のプロセスの書き込みは 5 秒おきに読み直す。
  const federationSettings = new PortSettingsStore(dbPort);
  const configRepo = makeDiscordConfigRepo(dbPort);
  await Promise.all([federationSettings.ready, configRepo.ready]);
  startKvConfigRefresh(dbPort, undefined, (message) => log.warn(message));
  const secretBox = loadSecretBox({
    envValue: process.env.CONCORDIA_SECRET_KEY,
    keyFile: join(process.cwd(), "concordia.secret.key"),
  });
  const existingLease = readWorkflowWorkerLease(configRepo);
  if (existingLease && existingLease.pid !== process.pid) {
    throw new Error(`workflow-worker already active pid=${existingLease.pid}`);
  }
  const lease = await startWorkflowWorkerLease(configRepo);
  const workspaceRoot = cfg.workspaceRoot || cfg.spawnDefaultCwd;
  const adminState = new AdminState(federationSettings, {
    workspaceRoot,
    workspaceRoots: cfg.workspaceRoots.length ? cfg.workspaceRoots : (workspaceRoot ? [workspaceRoot] : []),
    githubOrg: cfg.githubOrg,
    lictorDevPath: workspaceRoot ? join(workspaceRoot, "Lictor") : "",
    reaperSessionEndGraceSec: cfg.reaperSessionEndGraceSec,
  }, secretBox, (message) => log.warn(message));
  setLictorLauncherResolver(() => resolveLictorLauncher(adminState));
  setConcordiaAddress(() => ({ host: cfg.host, port: cfg.port }));
  setWorkspaceRootsResolver(() => adminState.getWorkspaceRoots());

  const concordiaUrl = `http://${cfg.host}:${cfg.port}`;
  // キュー払い出しの launch でも main プロセスと同じ kind 別マニュアルを差し込む
  // (seed は main プロセスの boot が担う。 ここは read-only)。
  const injectManualsRepo = new InjectManualsRepo(dbPort);
  const majorInjectEditor = new MajorInjectEditor(new MajorInjectRepo(dbPort), injectManualsRepo, new DelegationTemplatePromptRepo(dbPort));
  // 上書きの写しを読んでからプロンプトを組み立てる (起動時の移し替えもここで済ませる)。 別のプロセスの編集は 15 秒おきに読み直す。
  await majorInjectEditor.ready;
  majorInjectEditor.startOverrideRefresh(15_000, (message) => log.warn(message));
  const service = new DelegationService({ refuseLaunch: personalContractDelegationGate,
    modelQuota: collectDelegationModelQuota,
    agyClaudeRemainingPct: () => collectAgyClaudeRemainingPct(),
    roleMap: createRoleMapSource(dbPort),
    repo: delegationRepo,
    concordiaUrl,
    siteId: () => resolveFederationSiteId(
      federationSettings,
      readFederationEnv(process.env, { deferListenerPortValidation: true }),
    ),
    effortBlackbox: new DelegationEffortBlackbox(db, runClaude),
    injectManual: async (kind) => (await injectManualsRepo.get(kind))?.content ?? null,
    majorInject: majorInjectEditor.resolve,
    allowDomainPreamble: (parentSessionId, targetRepo) => allowDelegationDomainPreamble({
      sessions, projectCodes, resolveLinks: contextLinks,
    }, parentSessionId, targetRepo),
  });
  const queue = new DelegationQueue({
    repo: delegationRepo,
    // 占有数は claim のトランザクションの中で数えるので、 渡された tx の上で読む。
    sessions: { findSession: (id, on) => (on ? new SessionsRepo(on) : sessions).findSession(id) },
    resolveMaxConcurrency: () => adminState.getDelegationMaxConcurrency(),
    spawnQueued: (run) => service.spawnQueuedRun(run),
    keepAlive: true,
  });
  service.setQueue(queue);

  let shutdownPromise: Promise<void> | null = null;
  const shutdown = (): Promise<void> => {
    if (shutdownPromise) return shutdownPromise;
    shutdownPromise = (async () => {
      try {
        await queue.stopAndDrain();
      } finally {
        await lease.stop();
        await processKvs.stop();
        closeDb();
      }
    })();
    return shutdownPromise;
  };
  let exitRequested = false;
  const requestExit = (code: number): void => {
    if (exitRequested) return;
    exitRequested = true;
    void shutdown()
      .catch((error) => log.error({ err: error }, "workflow worker shutdown failed"))
      .finally(() => process.exit(code));
  };
  const exitAfterLeaseLoss = (reason: string): void => {
    log.error({ reason }, "workflow worker lease lost; stopping consumer");
    requestExit(1);
  };
  void lease.lost.then(exitAfterLeaseLoss);
  process.once("SIGINT", () => requestExit(0));
  process.once("SIGTERM", () => requestExit(0));
  if (!lease.owns()) {
    await shutdown();
    throw new Error("workflow worker lease lost during initialization");
  }
  queue.start();
  await queue.drain();
  if (exitRequested) return;
  log.info("workflow worker started (delegation queue consumer)");
}

main().catch((error) => {
  log.error({ err: error }, "workflow worker failed");
  process.exit(1);
});
