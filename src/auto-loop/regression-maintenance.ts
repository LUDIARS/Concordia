import { randomUUID } from "node:crypto";
import { autoLoopBusinessDate, canReserve } from "./policy.js";
import { addRegressionDays, regressionAction, regressionLifetime } from "./regression-policy.js";
import type { AutoLoopRepository } from "./repository.js";
import type {
  LoopCapacity, Regression, RegressionJob, RegressionOutcome, RegressionSource, RegressionStage, TestArtifact,
} from "./regression-repository.js";

export interface RegressionPr {
  id: string;
  status: string;
  revision: string | null;
  updatedAt: number;
}

type Attempt = { status: "active" | "passed" | "failed" | "unknown"; pr: RegressionPr | null };
type MaintenancePorts = {
  repository: AutoLoopRepository;
  sources(day: string): Promise<RegressionSource[]>;
  attempt(job: RegressionJob, regression: Regression): Promise<Attempt | null>;
  readArtifact(regression: Regression, revision: string): Promise<TestArtifact>;
  verifyRemoval(regression: Regression, revision: string): Promise<void>;
  dispatch(job: RegressionJob, regression: RegressionSource & { artifact?: TestArtifact | null }): Promise<boolean>;
  issue(regression: Regression): Promise<string>;
  capacity(): LoopCapacity | Promise<LoopCapacity>;
  retention(): { days: number; runs: number };
  now(): number;
  warn(context: string, error: unknown): void;
};

const RECEIPT_GRACE_MS = 120_000;

export class RegressionMaintenance {
  constructor(private readonly ports: MaintenancePorts) {}

  async run(ownsWork: () => boolean): Promise<void> {
    const { repository } = this.ports;
    const ledger = repository.regressions;
    const day = () => autoLoopBusinessDate(this.ports.now());
    const current = new Map((await ledger.current()).map(row => [row.id, row]));
    for (const job of await ledger.pending()) {
      const row = current.get(job.regressionId);
      if (!row) continue;
      try { await this.reconcile(job, row, day); }
      catch (error) { this.ports.warn(`regression ${job.key}`, error); }
    }
    if (!ownsWork()) return;
    const busy = new Set((await ledger.pending()).map(job => job.regressionId));
    for (const row of await ledger.current()) {
      if (!ownsWork()) return;
      try {
        if (row.issueDay && !row.issueRef) {
          const ref = await this.ports.issue(row);
          await ledger.recordIssue(row, ref, day());
        }
      } catch (error) { this.ports.warn(`regression issue ${row.id}`, error); }
      if (!ownsWork()) return;
      if (!row.artifact || busy.has(row.id)) continue;
      const today = day();
      const action = regressionAction(row, today);
      if (action === "hold") {
        await ledger.report(row.id, today, "hold", "期間または実行回数の上限に到達。直近の成功を確認できず、削除を保留しました。");
      } else if (action === "run" || action === "remove") {
        const job = this.job(row.id, action, today);
        if (await ledger.reserve(job, await this.ports.capacity())) await this.dispatch(job, row);
      }
    }
    if (ownsWork()) await this.discover(ownsWork);
  }

  private async discover(ownsWork: () => boolean): Promise<void> {
    const { repository } = this.ports;
    const ledger = repository.regressions;
    const isOn = async () => await repository.stampede() || (await repository.enabled()).size > 0
      || (await repository.enabledCategories()).size > 0;
    if (!await isOn()) return;
    const today = autoLoopBusinessDate(this.ports.now());
    const previous = await ledger.lastCollectedDay();
    const closed = previous ? addRegressionDays(previous, 1) : addRegressionDays(today, -1);
    if (closed < today) {
      try {
        const sources = await this.ports.sources(closed);
        if (!ownsWork() || !await isOn()) return;
        const targeted: RegressionSource[] = [];
        for (const source of sources) {
          const merges: RegressionSource["merges"] = [];
          for (const merge of source.merges) {
            if (await repository.isTarget({ project: source.project, category: merge.category })) merges.push(merge);
          }
          if (merges.length) targeted.push({ ...source, merges });
        }
        await ledger.collect(closed, targeted);
      } catch (error) {
        this.ports.warn(`regression merges ${closed}`, error);
      }
    }
    const busy = new Set((await ledger.pending()).map(job => job.regressionId));
    for (const row of await ledger.current()) {
      if (!ownsWork()) return;
      const { limit, globalLimit, globalUsed } = await this.ports.capacity();
      if (!canReserve(limit, await ledger.slotsUsed(), globalLimit, globalUsed)) return;
      if (row.artifact || busy.has(row.id) || !await this.anyTarget(row)) continue;
      const job = this.job(row.id, "create", today);
      if (await ledger.reserve(job, await this.ports.capacity())) await this.dispatch(job, row);
    }
  }

  private async anyTarget(row: Regression): Promise<boolean> {
    for (const merge of row.merges) {
      if (await this.ports.repository.isTarget({ project: row.project, category: merge.category })) return true;
    }
    return false;
  }

  private job(id: string, stage: RegressionStage, day: string): RegressionJob {
    return { regressionId: id, stage, day, key: stage === "run" ? `${id}:run:${day}` : `${id}:${stage}`,
      runId: randomUUID(), reservedAt: this.ports.now() };
  }

  private async dispatch(job: RegressionJob, source: RegressionSource & { artifact?: TestArtifact | null }): Promise<void> {
    try {
      if (await this.ports.dispatch(job, source)) return;
    } catch (error) { this.ports.warn(`regression dispatch ${job.key}`, error); }
    // An interrupted or rejected invocation is reconciled using only the reserved run id.
    // Do not open a second request while the original acceptance is uncertain.
    this.ports.warn(`regression dispatch ${job.key}`, "委託受付の照合待ち");
  }

  private async reconcile(job: RegressionJob, row: Regression, day: () => string): Promise<void> {
    const ledger = this.ports.repository.regressions;
    const attempt = await this.ports.attempt(job, row);
    if (!attempt) {
      if (this.ports.now() - job.reservedAt < RECEIPT_GRACE_MS) return;
      if (job.stage === "run") {
        await ledger.settle(job, day(), { kind: "unknown", detail: `${job.day} の日次実行は委託受付を確認できませんでした。` });
      } else if (await ledger.releaseSlot(job)) {
        await ledger.report(row.id, day(), job.key, `委託受付を確認できません。相関 ID ${job.runId}`);
      }
      return;
    }
    if (attempt.status === "active") return;
    if (job.stage === "run") {
      const result = attempt.status;
      const label = { passed: "成功", failed: "回帰を検出", unknown: "実行結果を確認できません" }[result];
      await ledger.settle(job, day(), { kind: result, detail: `${job.day} の日次実行 ${label} (${job.runId})` });
      return;
    }
    const released = await ledger.releaseSlot(job);
    const pr = attempt.pr;
    if (pr?.status === "closed") {
      await ledger.settle(job, day(), { kind: "unknown", detail: `PR ${pr.id} がマージされずに終了。相関 ID ${job.runId}` });
      return;
    }
    if (!pr || pr.status !== "merged" || !pr.revision || !Number.isFinite(pr.updatedAt)) {
      if (released) await ledger.report(row.id, day(), job.key, `マージの確認待ち。相関 ID ${job.runId}`);
      return;
    }
    let outcome: RegressionOutcome;
    if (job.stage === "create") {
      const artifact = await this.ports.readArtifact(row, pr.revision);
      const retention = this.ports.retention();
      const lifetime = regressionLifetime(pr.updatedAt, retention.days);
      outcome = { kind: "created", ...lifetime, pr: pr.id, artifact, maxRuns: retention.runs,
        detail: `作成済み ${artifact.paths.join(", ")} / 元 PR ${row.merges.map(merge => merge.id).join(", ")} / 作成 PR ${pr.id} / ${retention.runs} 回または ${lifetime.expiresOn} まで` };
    } else {
      await this.ports.verifyRemoval(row, pr.revision);
      outcome = { kind: "removed", pr: pr.id, detail: `削除済み PR ${pr.id}` };
    }
    await ledger.settle(job, day(), outcome);
  }
}
