import { breakerReason, canCooldown, formatBreakerAlert, type BreakerConfig, type BreakerTarget } from "./circuit-breaker.js";
import type { DbQueryable } from "../db/port/types.js";
import type { BreakerSnapshot, CircuitBreakerRepository } from "./circuit-breaker-repo.js";

interface BreakerPorts {
  now: () => number;
  isCostBlocked: () => boolean;
  /** 走っている管理の依頼の数。 遮断器のトランザクションの口 (db) で数える。 */
  countManagedRuns: (db: DbQueryable) => Promise<number>;
  postAlert: (text: string) => Promise<boolean>;
  sessionLink: (sessionId: string) => Promise<string | null>;
}

type ExternalError = "run_id_conflict" | "run_already_finished" | "run_not_found";
type ExternalResult = { breaker: BreakerSnapshot } | { error: ExternalError };

export class CircuitBreakerService {
  private alertInFlight: Promise<void> | null = null;

  constructor(private readonly repo: CircuitBreakerRepository, private readonly ports: BreakerPorts) {}

  /** 呼ぶ側のトランザクションの中で使う版 (管理の依頼の払い出しなど)。 */
  on(tx: DbQueryable): CircuitBreakerService {
    return new CircuitBreakerService(this.repo.on(tx), this.ports);
  }

  async snapshot(): Promise<BreakerSnapshot> {
    return this.repo.transaction(async (repo) => this.readCurrent(repo, this.ports.now()));
  }

  async check(runId: string, target: BreakerTarget): Promise<ExternalResult> {
    return this.repo.transaction(async (repo): Promise<ExternalResult> => {
      const now = this.ports.now();
      const state = await this.readCurrent(repo, now);
      if (state.status === "OPEN") return { breaker: state };
      const existing = await repo.startOf(runId);
      if (existing) {
        if (existing.project_code !== target.project_code || existing.target_key !== target.target_key) return { error: "run_id_conflict" };
        if (await repo.resultOf(runId)) return { error: "run_already_finished" };
        return { breaker: state };
      }
      const breaker = await this.checkStart(repo, target, state, now);
      if (breaker.status === "CLOSED") await repo.recordStart("external_start", target, now, runId);
      return { breaker };
    });
  }

  /** claim は遮断器と同じトランザクションの中で呼ぶ (on(tx) で作った版から呼ぶこと)。 */
  async admitManaged<T>(target: BreakerTarget, claim: () => Promise<T | null>): Promise<T | null> {
    return this.repo.transaction(async (repo) => {
      const now = this.ports.now();
      if ((await this.checkStart(repo, target, await this.readCurrent(repo, now), now)).status === "OPEN") return null;
      const claimed = await claim();
      if (claimed !== null) await repo.recordStart("managed_start", target, now);
      return claimed;
    });
  }

  async report(runId: string, result: "failure" | "success", sessionId: string | null): Promise<ExternalResult> {
    return this.repo.transaction(async (repo): Promise<ExternalResult> => {
      const target = await repo.startOf(runId);
      if (!target) return { error: "run_not_found" };
      const prior = await repo.resultOf(runId);
      if (prior === result) return { breaker: await this.readCurrent(repo, this.ports.now()) };
      if (prior) return { error: "run_already_finished" };
      return { breaker: await this.recordResult(repo, result, { ...target, session_id: sessionId ?? target.session_id }, runId) };
    });
  }

  async recordFailure(target: BreakerTarget): Promise<void> {
    await this.repo.transaction(async (repo) => this.recordResult(repo, "failure", target));
  }

  async recordSuccess(target: BreakerTarget): Promise<void> {
    await this.repo.transaction(async (repo) => this.recordResult(repo, "success", target));
  }

  async trip(target: BreakerTarget | null): Promise<BreakerSnapshot> {
    return this.repo.transaction(async (repo) => {
      await repo.trip("manual", target, this.ports.now());
      return repo.snapshot();
    });
  }

  async reset(): Promise<BreakerSnapshot> {
    return this.repo.transaction(async (repo) => {
      await repo.reset(this.ports.now());
      return repo.snapshot();
    });
  }

  async configure(patch: Partial<BreakerConfig>): Promise<BreakerSnapshot> {
    return this.repo.transaction(async (repo) => {
      await repo.updateConfig({ ...(await repo.snapshot()).config, ...patch });
      return this.readCurrent(repo, this.ports.now());
    });
  }

  flushAlerts(): Promise<void> {
    this.alertInFlight ??= this.deliverAlert().finally(() => { this.alertInFlight = null; });
    return this.alertInFlight;
  }

  private async deliverAlert(): Promise<void> {
    const alert = await this.repo.nextAlert();
    if (!alert) return;
    const link = alert.target?.session_id ? await this.ports.sessionLink(alert.target.session_id) : null;
    if (await this.ports.postAlert(formatBreakerAlert(alert.reason, alert.target, link))) {
      await this.repo.markAlertDelivered(alert.id, this.ports.now());
    }
  }

  private async checkStart(repo: CircuitBreakerRepository, target: BreakerTarget, state: BreakerSnapshot, now: number): Promise<BreakerSnapshot> {
    if (state.status === "OPEN") return state;
    const reason = breakerReason(state.config, {
      costBlocked: this.ports.isCostBlocked(),
      failures: state.consecutive_failures,
      start: {
        ...await repo.startCounts(target, now),
        active: await this.ports.countManagedRuns(repo.queryable) + await repo.activeExternalRuns(),
      },
    });
    if (!reason) return state;
    await repo.trip(reason, target, now);
    return repo.snapshot();
  }

  private async recordResult(repo: CircuitBreakerRepository, result: "failure" | "success", target: BreakerTarget, runId?: string): Promise<BreakerSnapshot> {
    const now = this.ports.now();
    await this.readCurrent(repo, now);
    await repo.recordResult(result, target, now, runId);
    const state = await repo.snapshot();
    const reason = breakerReason(state.config, { costBlocked: false, failures: state.consecutive_failures, start: null });
    if (reason && state.status === "CLOSED") {
      await repo.trip(reason, target, now);
      return repo.snapshot();
    }
    return state;
  }

  private async readCurrent(repo: CircuitBreakerRepository, now: number): Promise<BreakerSnapshot> {
    const state = await repo.snapshot();
    if (!canCooldown(state.opened_at, state.config.cooldown_ms, now)) return state;
    await repo.reset(now);
    return repo.snapshot();
  }
}
