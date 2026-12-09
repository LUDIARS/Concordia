/** Standalone durable OS-control queue consumer. */
import { hostname } from "node:os";
import { loadConfig } from "./shared/config.js";
import { createChildLogger } from "./shared/logger.js";
import { sealSeparateAccountKeys } from "./rules/separate-account-key.js";
import { reportBuildStaleness } from "./runtime/build-freshness.js";
import { closeDb, openDbPort } from "./db/index.js";
import { legacySqliteDatabase } from "./db/port/sqlite-driver.js";
import { ControlJobsRepo } from "./db/control-jobs-repo.js";
import { SessionsRepo } from "./db/sessions-repo.js";
import { ControlJobWorker, makeControlJobExecutor } from "./control/control-job-worker.js";

const log = createChildLogger("control-worker");

async function main(): Promise<void> {
  // 別アカウントの API キーを env から外して手元に持つ (子プロセスへ引き継がせない)。
  sealSeparateAccountKeys();
  // このワーカーも dist 実行なので、 ソースを直して main へ入れてもプロセスは
  // 古い dist を動かし続ける。 health を持たないぶん気づく手がかりが無いので、
  // 起動時に 1 行だけ警告を出す (Memoria #2000)。 起動は止めない。
  await reportBuildStaleness((message, err) => {
    if (err === undefined) log.warn(message);
    else log.warn({ err }, message);
  });
  const config = loadConfig();
  // DB は口の上で開く (migration も口の上で当てる)。 control のジョブの repo は口を使う。 まだ同期で書かれた
  // セッションの repo へは、 移行の間の橋渡しで同じ接続を渡す (spec/design/db-port.md §5)。
  const dbPort = await openDbPort(config.dbPath);
  const jobs = new ControlJobsRepo(dbPort);
  const sessions = new SessionsRepo(legacySqliteDatabase(dbPort));
  const worker = new ControlJobWorker(jobs, {
    owner: `${hostname()}:${process.pid}`,
    executor: makeControlJobExecutor({ sessions }),
  });
  worker.start();
  log.info("control worker started (durable OS-control queue consumer)");

  let stopping = false;
  const shutdown = async (): Promise<void> => {
    if (stopping) return;
    stopping = true;
    await worker.stop();
    closeDb();
  };
  process.once("SIGINT", () => { void shutdown().finally(() => process.exit(0)); });
  process.once("SIGTERM", () => { void shutdown().finally(() => process.exit(0)); });
}

main().catch((error) => {
  log.error({ err: error }, "control worker failed");
  process.exit(1);
});
