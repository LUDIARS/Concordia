import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { loadConfig } from "./shared/config.js";
import { createChildLogger } from "./shared/logger.js";
import { reportBuildStaleness } from "./runtime/build-freshness.js";
import { openDbPort, closeDb } from "./db/index.js";
import { SessionsRepo } from "./db/sessions-repo.js";
import { makeDiscordConfigRepo } from "./db/discord-repo.js";
import { AdminState } from "./admin/state.js";
import { PortSettingsStore } from "./admin/settings-store.js";
import { startKvConfigRefresh } from "./db/kv-config-table.js";
import type { WorkerLeaseHandle } from "./shared/worker-lease.js";
import { createCostRuntime, startCostWorkerLease } from "./bootstrap/cost.js";
import { loadSecretBox } from "./shared/secret-box.js";
import { sealSeparateAccountKeys } from "./rules/separate-account-key.js";
import { adoptProcessCredentials } from "./db/process-credentials.js";
import { startProcessKvs } from "./kvs/process-kvs.js";
import { eventBus } from "./events.js";

const log = createChildLogger("cost-worker");

function loadDotEnv(file: string): void {
  if (!existsSync(file)) return;
  for (const raw of readFileSync(file, "utf8").split(/\r?\n/)) {
    const line = raw.trim();
    if (!line || line.startsWith("#")) continue;
    const eq = line.indexOf("=");
    if (eq < 0) continue;
    const key = line.slice(0, eq).trim();
    let val = line.slice(eq + 1).trim();
    if ((val.startsWith('"') && val.endsWith('"')) || (val.startsWith("'") && val.endsWith("'"))) {
      val = val.slice(1, -1);
    }
    if (process.env[key] === undefined) process.env[key] = val;
  }
}

async function main(): Promise<void> {
  // 別アカウントの API キーと DB・KVS の資格情報を、 子プロセスを起動する処理 (ビルドの鮮度確認) より前に env から外す。
  sealSeparateAccountKeys();
  adoptProcessCredentials(process.env);
  // このワーカーも dist 実行なので、 ソースを直して main へ入れてもプロセスは
  // 古い dist を動かし続ける。 health を持たないぶん気づく手がかりが無いので、
  // 起動時に 1 行だけ警告を出す (Memoria #2000)。 起動は止めない。
  await reportBuildStaleness((message, err) => {
    if (err === undefined) log.warn(message);
    else log.warn({ err }, message);
  });
  loadDotEnv(join(process.cwd(), ".env"));
  // 別アカウントの API キーを env から外して手元に持つ (子プロセスへ引き継がせない。 .env の読み込み後に行う)。
  sealSeparateAccountKeys();
  adoptProcessCredentials(process.env);
  const cfg = loadConfig();
  // KVS (使うときだけ): Codex の枠の写しを使い、 イベントを本体へ中継する (src/db/credential-distribution.ts)。
  const processKvs = await startProcessKvs({ code: "concordia-cost", bus: eventBus });
  // DB は口の上で開く (migration も口の上で当てる)。 repo はすべて口を使う (spec/design/db-port.md §5)。
  const dbPort = await openDbPort(cfg.dbPath);
  const sessions = new SessionsRepo(dbPort);
  const configRepo = makeDiscordConfigRepo(dbPort);
  // 設定の表は写しから同期で読む。 別のプロセスの書き込みは 5 秒おきに読み直す。
  const settingsStore = new PortSettingsStore(dbPort);
  await Promise.all([settingsStore.ready, configRepo.ready]);
  const stopSettingsRefresh = startKvConfigRefresh(dbPort, undefined, (message) => log.warn(message));
  const secretBox = loadSecretBox({
    envValue: process.env.CONCORDIA_SECRET_KEY,
    keyFile: join(process.cwd(), "concordia.secret.key"),
  });
  const workspaceRootDefault = cfg.workspaceRoot || cfg.spawnDefaultCwd;
  const adminState = new AdminState(settingsStore, {
    workspaceRoot: workspaceRootDefault,
    workspaceRoots: cfg.workspaceRoots.length ? cfg.workspaceRoots : (workspaceRootDefault ? [workspaceRootDefault] : []),
    githubOrg: cfg.githubOrg,
    reactionWorkflowEnabled: process.env.CONCORDIA_REACTION_WORKFLOW === "1",
    lictorDevPath: workspaceRootDefault ? join(workspaceRootDefault, "Lictor") : "",
    reaperSessionEndGraceSec: cfg.reaperSessionEndGraceSec,
  }, secretBox, (message) => log.warn(message));

  const runtime = createCostRuntime({
    db: dbPort,
    sessionsRepo: sessions,
    getDailyTokenBudget: () => adminState.getDailyTokenBudget(),
    log,
  });
  let lease: WorkerLeaseHandle | null = null;
  let workflowWatch: ReturnType<typeof setInterval> | null = null;
  let shutdownPromise: Promise<void> | null = null;
  const shutdown = (): Promise<void> => {
    if (shutdownPromise) return shutdownPromise;
    shutdownPromise = Promise.resolve().then(async () => {
      if (workflowWatch) clearInterval(workflowWatch);
      workflowWatch = null;
      runtime.stop();
      stopSettingsRefresh();
      const releasing = lease;
      lease = null;
      // 行を手放す書き込みを終えてから DB を閉じる。
      await releasing?.stop();
      await processKvs.stop();
      closeDb();
    });
    return shutdownPromise;
  };
  const observeLease = (activeLease: WorkerLeaseHandle): void => {
    void activeLease.lost.then((reason) => {
      log.error({ reason }, "cost worker lease lost; stopping sampler");
      return shutdown()
        .catch((error) => log.error({ err: error }, "cost worker shutdown failed"))
        .finally(() => process.exit(1));
    });
  };
  // lease を取るのは非同期になった。 前の回が終わる前に次の回が来たら飛ばす (二重に lease を取らない)。
  let syncing = false;
  const syncWorkflow = async (): Promise<void> => {
    if (syncing || shutdownPromise) return;
    syncing = true;
    try {
      await syncWorkflowOnce();
    } finally {
      syncing = false;
    }
  };
  const runSyncWorkflow = (): void => {
    void syncWorkflow().catch((error: unknown) => log.warn({ err: (error as Error).message }, "cost worker workflow sync failed"));
  };
  const syncWorkflowOnce = async (): Promise<void> => {
    if (!adminState.isWorkflowEnabled("cost")) {
      if (runtime.isRunning()) runtime.stop();
      if (lease) {
        const releasing = lease;
        lease = null;
        await releasing.stop();
      }
      return;
    }
    if (!lease) {
      lease = await startCostWorkerLease(configRepo);
      observeLease(lease);
    }
    if (!lease.owns()) return;
    if (!runtime.isRunning()) runtime.start();
  };
  await syncWorkflow();
  // この interval は「ワークフローの有効・無効を追う仕掛け」であると同時に、
  // このプロセスが生き続ける唯一の理由でもある。 unref すると、 lease の heartbeat
  // (worker-lease.ts も unref) と runtime のタイマー以外に event loop を保持する
  // ハンドルが無いため、 "cost worker started" を出した直後に exit 0 で正常終了する。
  // 姉妹 worker の chat-worker が unref で成立するのは backend への WebSocket が
  // ハンドルを持つからで、 cost worker には対応するものが無い。
  workflowWatch = setInterval(runSyncWorkflow, 5_000);
  log.info("cost worker started");

  process.once("SIGINT", () => {
    void shutdown().catch((error) => log.error({ err: error }, "cost worker shutdown failed"))
      .finally(() => process.exit(0));
  });
  process.once("SIGTERM", () => {
    void shutdown().catch((error) => log.error({ err: error }, "cost worker shutdown failed"))
      .finally(() => process.exit(0));
  });
}

main().catch((err) => {
  log.error({ err }, "cost worker failed");
  process.exit(1);
});
