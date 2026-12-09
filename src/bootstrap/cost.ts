import type { DbPort } from "../db/port/types.js";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DiscordConfigRepo } from "../db/discord-repo.js";
import { CostBudgetRepo } from "../cost/cost-budget-repo.js";
import { CostUsageTracker } from "../cost/usage-tracker.js";
import { CostBlockSnapshot } from "../cost/cost-block-snapshot.js";
import { cachedRecentLogTotals } from "../cost/log-totals-cache.js";
import { readRecentAgyBudgetUsage } from "../cost/agy-recent-usage.js";
import { cachedChannelCostReader } from "../cost/channel-cost-cache.js";
import { collectUsageSamples } from "../cost/usage-sampler.js";
import { collectCostReport } from "../cost/cost-report.js";
import { collectLimitSamples } from "../cost/limit-sampler.js";
import { withoutUnsourcedLimitSamples } from "../cost/unsourced-limit-providers.js";
import { OWNER_CLAUDE_LIMIT_PROVIDER, readOwnerClaudeLimitSample } from "../cost/claude-owner-statusline.js";
import { CostUsageSamplesRepo } from "../db/cost-usage-samples-repo.js";
import { CostLimitSamplesRepo } from "../db/cost-limit-samples-repo.js";
import { CostOneShotCallsRepo } from "../db/cost-one-shot-calls-repo.js";
import {
  readWorkerLease,
  startWorkerLease,
  WORKER_HEARTBEAT_MS,
  WORKER_LEASE_CHECK_MS,
  WORKER_LEASE_TTL_MS,
  type WorkerLease,
  type WorkerLeaseHandle,
} from "../shared/worker-lease.js";

export type CostMode = "embedded" | "worker" | "off";

const COST_SAMPLE_INTERVAL_MS = 2 * 60 * 1000;
const USAGE_SAMPLE_INTERVAL_MS = 10 * 60 * 1000;
const USAGE_SAMPLE_RETENTION_SEC = 60 * 24 * 60 * 60;
// CC-COST-LIMIT-HISTORY-90D: Memoria's three-month graph reads these observations from Cc.
const LIMIT_SAMPLE_RETENTION_SEC = 90 * 24 * 60 * 60;
const STARTUP_SAMPLE_DELAY_MS = readPositiveIntEnv("CONCORDIA_COST_STARTUP_SAMPLE_DELAY_MS", 2_000);
const COST_WORKER_LEASE_KEY = "cost_worker_lease";
const COST_WORKER_ROLE = "cost-sampler";

export const COST_WORKER_LEASE_TTL_MS = WORKER_LEASE_TTL_MS;
export const COST_WORKER_HEARTBEAT_MS = WORKER_HEARTBEAT_MS;
export const COST_WORKER_CHECK_MS = WORKER_LEASE_CHECK_MS;

export function readCostMode(env: NodeJS.ProcessEnv = process.env): CostMode {
  const raw = (env.CONCORDIA_COST_MODE ?? "").trim().toLowerCase();
  if (raw === "off" || raw === "worker") return raw;
  return "embedded";
}

export function costEmbeddedEnabled(env: NodeJS.ProcessEnv = process.env): boolean {
  return readCostMode(env) === "embedded";
}

export function readCostWorkerLease(repo: DiscordConfigRepo, now: number = Date.now()): WorkerLease | null {
  return readWorkerLease(repo, {
    key: COST_WORKER_LEASE_KEY,
    role: COST_WORKER_ROLE,
    now,
    ttlMs: COST_WORKER_LEASE_TTL_MS,
  });
}

export function startCostWorkerLease(
  repo: DiscordConfigRepo,
  opts: { pid?: number; now?: () => number } = {},
): Promise<WorkerLeaseHandle> {
  return startWorkerLease(repo, {
    key: COST_WORKER_LEASE_KEY,
    role: COST_WORKER_ROLE,
    pid: opts.pid,
    now: opts.now,
    heartbeatMs: COST_WORKER_HEARTBEAT_MS,
  });
}

export interface CostLeaseWatchDeps {
  mode: CostMode;
  /** Cost workflow が無効なら、 lease の状態にかかわらず embedded sampler を止める。 */
  isWorkflowEnabled?: () => boolean;
  runtime: Pick<CostRuntime, "isRunning" | "start" | "stop">;
  readLease: () => WorkerLease | null;
  log: { info: (msg: string) => void; warn: (msg: string) => void };
  /** worker モードで lease 失効を検知したときの通知。 1 停止につき 1 回だけ呼ぶ。 */
  reportWorkerDown: (lastLease: WorkerLease | null) => void;
}

/**
 * cost-worker lease の周期 watch tick。
 *
 * chat/workflow の worker watch と対称にする:
 * - lease が生きていれば embedded サンプラを止める (worker に譲る)。
 * - lease が失効したら、 embedded モードは自前サンプラを再開、
 *   worker モードは自動フォールバック先が無いので warn + reportWorkerDown で
 *   人間/errors チャンネルに可視化する (2026-07-15 に worker が黙って死に、
 *   cost 計測が数日止まっていた実害への対処)。
 */
export function createCostLeaseWatchTick(deps: CostLeaseWatchDeps): () => void {
  let workerDownReported = false;
  let lastLease: WorkerLease | null = null;
  let workflowWasDisabled = false;
  return () => {
    if (deps.isWorkflowEnabled && !deps.isWorkflowEnabled()) {
      workflowWasDisabled = true;
      workerDownReported = false;
      if (deps.runtime.isRunning()) {
        deps.log.info("workflow.cost disabled; stopping embedded cost sampler");
        deps.runtime.stop();
      }
      return;
    }
    if (workflowWasDisabled) {
      // cost-worker は 5 秒周期で flag を見て lease を再取得する。再有効化直後の 1 tick は
      // その猶予に充て、lease 再取得前の瞬間を worker down と誤報しない。
      workflowWasDisabled = false;
      return;
    }
    const lease = deps.readLease();
    if (lease) {
      lastLease = lease;
      workerDownReported = false;
      if (deps.runtime.isRunning()) {
        deps.log.warn("live cost-worker lease detected; stopping embedded cost sampler");
        deps.runtime.stop();
      }
      return;
    }
    if (deps.mode === "embedded") {
      if (!deps.runtime.isRunning()) {
        deps.log.warn("cost-worker lease expired; restoring embedded cost sampler");
        deps.runtime.start();
      }
      return;
    }
    if (deps.mode === "worker" && !workerDownReported) {
      workerDownReported = true;
      deps.log.warn("cost-worker lease expired; cost sampling is down (worker mode has no auto-fallback)");
      deps.reportWorkerDown(lastLease);
    }
  };
}

export interface CostRuntimeDeps {
  db: DbPort;
  sessionsRepo: SessionsRepo;
  getDailyTokenBudget: () => number;
  log?: { info: (msg: string) => void; warn: (msg: string) => void };
  /** 上限サンプルの元になる集計。既定は collectCostReport (テストで差し替える)。 */
  collectReport?: typeof collectCostReport;
}

export interface CostRuntime {
  budgetRepo: CostBudgetRepo;
  tracker: CostUsageTracker;
  /**
   * 同期の判定へ渡す「予算を超えて止めているか」 の写し (cost-block-snapshot.ts)。 サンプラの起動・停止とは
   * 別に、 呼ぶ側が start する (worker モードでも本体は DB を読み直す)。
   */
  blockSnapshot: CostBlockSnapshot;
  usageSamplesRepo: CostUsageSamplesRepo;
  limitSamplesRepo: CostLimitSamplesRepo;
  oneShotsRepo: CostOneShotCallsRepo;
  start(): void;
  stop(): void;
  isRunning(): boolean;
  sampleOnce(): Promise<void>;
  sampleLimitsOnce(): Promise<void>;
}

export function createCostRuntime(deps: CostRuntimeDeps): CostRuntime {
  const budgetRepo = new CostBudgetRepo(deps.db);
  const tracker = new CostUsageTracker({
    repo: budgetRepo,
    getBudget: deps.getDailyTokenBudget,
    enumerate: cachedRecentLogTotals,
    enumerateAgy: readRecentAgyBudgetUsage,
  });
  const blockSnapshot = new CostBlockSnapshot({ readStatus: () => tracker.status(), log: deps.log });
  const usageSamplesRepo = new CostUsageSamplesRepo(deps.db);
  const limitSamplesRepo = new CostLimitSamplesRepo(deps.db);
  const oneShotsRepo = new CostOneShotCallsRepo(deps.db);

  let costSampleTimer: ReturnType<typeof setInterval> | null = null;
  let usageSampleTimer: ReturnType<typeof setInterval> | null = null;
  let limitSampleTimer: ReturnType<typeof setInterval> | null = null;
  let startupSampleTimer: ReturnType<typeof setTimeout> | null = null;

  const sampleOnce = async (): Promise<void> => {
    try {
      await tracker.sample();
      await blockSnapshot.refresh();
    } catch (e) {
      deps.log?.warn(`cost tracker sample failed: ${(e as Error).message}`);
    }
  };

  const sampleUsage = async (): Promise<void> => {
    try {
      const active = await deps.sessionsRepo.listSessions({ status: "active" });
      const nowSec = Math.floor(Date.now() / 1000);
      await usageSamplesRepo.insertMany(await collectUsageSamples(active, nowSec, cachedChannelCostReader));
      await usageSamplesRepo.pruneOlderThan(nowSec - USAGE_SAMPLE_RETENTION_SEC);
    } catch (e) {
      deps.log?.warn(`usage sampler failed: ${(e as Error).message}`);
    }
  };

  const sampleLimitsOnce = async (): Promise<void> => {
    try {
      const nowSec = Math.floor(Date.now() / 1000);
      const report = await (deps.collectReport ?? collectCostReport)(deps.sessionsRepo, { usageLog: deps.log });
      const previous = await limitSamplesRepo.listLatestByProvider();
      const samples = withoutUnsourcedLimitSamples(collectLimitSamples(report, nowSec));
      const ownerClaude = await readOwnerClaudeLimitSample(Math.floor(Date.now() / 1000));
      const lastOwner = previous.find(s => s.provider === OWNER_CLAUDE_LIMIT_PROVIDER);
      if (ownerClaude && (!lastOwner || ownerClaude.ts > lastOwner.ts)) samples.push(ownerClaude);
      await limitSamplesRepo.insertMany(samples);
      await limitSamplesRepo.pruneOlderThan(nowSec - LIMIT_SAMPLE_RETENTION_SEC);
    } catch (e) {
      deps.log?.warn(`cost limit sampler failed: ${(e as Error).message}`);
    }
  };

  return {
    budgetRepo,
    tracker,
    blockSnapshot,
    usageSamplesRepo,
    limitSamplesRepo,
    oneShotsRepo,
    start() {
      if (costSampleTimer || usageSampleTimer || limitSampleTimer) return;
      startupSampleTimer = setTimeout(() => {
        startupSampleTimer = null;
        void sampleOnce();
        void sampleUsage();
        void sampleLimitsOnce();
      }, STARTUP_SAMPLE_DELAY_MS);
      startupSampleTimer.unref?.();
      costSampleTimer = setInterval(() => { void sampleOnce(); }, COST_SAMPLE_INTERVAL_MS);
      usageSampleTimer = setInterval(() => { void sampleUsage(); }, USAGE_SAMPLE_INTERVAL_MS);
      limitSampleTimer = setInterval(() => { void sampleLimitsOnce(); }, USAGE_SAMPLE_INTERVAL_MS);
      costSampleTimer.unref?.();
      usageSampleTimer.unref?.();
      limitSampleTimer.unref?.();
      deps.log?.info(`cost runtime sampling started (startup delay ${STARTUP_SAMPLE_DELAY_MS}ms)`);
    },
    stop() {
      if (startupSampleTimer) clearTimeout(startupSampleTimer);
      if (costSampleTimer) clearInterval(costSampleTimer);
      if (usageSampleTimer) clearInterval(usageSampleTimer);
      if (limitSampleTimer) clearInterval(limitSampleTimer);
      startupSampleTimer = null;
      costSampleTimer = null;
      usageSampleTimer = null;
      limitSampleTimer = null;
      deps.log?.info("cost runtime sampling stopped");
    },
    isRunning() {
      return costSampleTimer !== null || usageSampleTimer !== null || limitSampleTimer !== null;
    },
    sampleOnce,
    sampleLimitsOnce,
  };
}

function readPositiveIntEnv(name: string, fallback: number): number {
  const raw = process.env[name];
  if (!raw) return fallback;
  const parsed = Number(raw);
  return Number.isFinite(parsed) && parsed > 0 ? Math.floor(parsed) : fallback;
}
