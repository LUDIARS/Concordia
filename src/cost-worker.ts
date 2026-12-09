import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { loadConfig } from "./shared/config.js";
import { createChildLogger } from "./shared/logger.js";
import { reportBuildStaleness } from "./runtime/build-freshness.js";
import { openDbPort, closeDb } from "./db/index.js";
import { legacySqliteDatabase } from "./db/port/sqlite-driver.js";
import { SessionsRepo } from "./db/sessions-repo.js";
import { makeDiscordConfigRepo } from "./db/discord-repo.js";
import { AdminState } from "./admin/state.js";
import { createCostRuntime, startCostWorkerLease } from "./bootstrap/cost.js";
import { loadSecretBox } from "./shared/secret-box.js";
import { sealSeparateAccountKeys } from "./rules/separate-account-key.js";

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
  // 別アカウントの API キーを、 子プロセスを起動する処理 (ビルドの鮮度確認) より前に env から外す。
  sealSeparateAccountKeys();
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
  const cfg = loadConfig();
  // DB は口の上で開く (migration も口の上で当てる)。 cost の repo は口を使う。 まだ同期で書かれた repo
  // (セッション・Discord 設定・管理設定) へは、 移行の間の橋渡しで同じ接続を渡す (spec/design/db-port.md §5)。
  const dbPort = await openDbPort(cfg.dbPath);
  const db = legacySqliteDatabase(dbPort);
  const sessions = new SessionsRepo(dbPort);
  const configRepo = makeDiscordConfigRepo(db);
  const secretBox = loadSecretBox({
    envValue: process.env.CONCORDIA_SECRET_KEY,
    keyFile: join(process.cwd(), "concordia.secret.key"),
  });
  const workspaceRootDefault = cfg.workspaceRoot || cfg.spawnDefaultCwd;
  const adminState = new AdminState(db, {
    workspaceRoot: workspaceRootDefault,
    workspaceRoots: cfg.workspaceRoots.length ? cfg.workspaceRoots : (workspaceRootDefault ? [workspaceRootDefault] : []),
    githubOrg: cfg.githubOrg,
    reactionWorkflowEnabled: process.env.CONCORDIA_REACTION_WORKFLOW === "1",
    lictorDevPath: workspaceRootDefault ? join(workspaceRootDefault, "Lictor") : "",
    reaperSessionEndGraceSec: cfg.reaperSessionEndGraceSec,
  }, secretBox);

  const runtime = createCostRuntime({
    db: dbPort,
    sessionsRepo: sessions,
    getDailyTokenBudget: () => adminState.getDailyTokenBudget(),
    log,
  });
  let lease: ReturnType<typeof startCostWorkerLease> | null = null;
  let workflowWatch: ReturnType<typeof setInterval> | null = null;
  let shutdownPromise: Promise<void> | null = null;
  const shutdown = (): Promise<void> => {
    if (shutdownPromise) return shutdownPromise;
    shutdownPromise = Promise.resolve().then(() => {
      if (workflowWatch) clearInterval(workflowWatch);
      workflowWatch = null;
      runtime.stop();
      lease?.stop();
      lease = null;
      closeDb();
    });
    return shutdownPromise;
  };
  const observeLease = (activeLease: ReturnType<typeof startCostWorkerLease>): void => {
    void activeLease.lost.then((reason) => {
      log.error({ reason }, "cost worker lease lost; stopping sampler");
      return shutdown()
        .catch((error) => log.error({ err: error }, "cost worker shutdown failed"))
        .finally(() => process.exit(1));
    });
  };
  const syncWorkflow = (): void => {
    if (!adminState.isWorkflowEnabled("cost")) {
      if (runtime.isRunning()) runtime.stop();
      if (lease) {
        lease.stop();
        lease = null;
      }
      return;
    }
    if (!lease) {
      lease = startCostWorkerLease(configRepo);
      observeLease(lease);
    }
    if (!lease.owns()) return;
    if (!runtime.isRunning()) runtime.start();
  };
  syncWorkflow();
  // この interval は「ワークフローの有効・無効を追う仕掛け」であると同時に、
  // このプロセスが生き続ける唯一の理由でもある。 unref すると、 lease の heartbeat
  // (worker-lease.ts も unref) と runtime のタイマー以外に event loop を保持する
  // ハンドルが無いため、 "cost worker started" を出した直後に exit 0 で正常終了する。
  // 姉妹 worker の chat-worker が unref で成立するのは backend への WebSocket が
  // ハンドルを持つからで、 cost worker には対応するものが無い。
  workflowWatch = setInterval(syncWorkflow, 5_000);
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
