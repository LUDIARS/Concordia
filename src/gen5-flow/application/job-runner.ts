/**
 * 送り手の永続ジョブの走らせ手 (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-03)。
 *
 * 2 本の列で回す: 振り分け・中継・Actio (短い) と、 再試遊 (長い、 同時 1 本)。 再試遊が 90 分走っていても
 * 振り分けは止まらない。 ジョブの状態は表 (gen5_jobs) にあるので、 再起動しても続きから回る。
 * timer はここが所有し、 stop で止めて走っている処理の終わりを待つ。
 */
import type { Gen5JobKind } from "../domain/driver-keys.js";
import type { Gen5EnabledProject, Gen5Job, Gen5JobStore, Gen5ProjectDirectory } from "./driver-ports.js";
import type { Gen5JobOutcome } from "./job-outcome.js";

export type Gen5JobHandler = (job: Gen5Job, project: Gen5EnabledProject, signal: AbortSignal) => Promise<Gen5JobOutcome>;

interface Lane {
  kinds: readonly Gen5JobKind[];
  /** 1 回の tick で取り出す上限。 */
  batch: number;
  busy: Promise<void> | null;
}

export class Gen5JobRunner {
  private readonly controller = new AbortController();
  private readonly lanes: Lane[] = [
    { kinds: ["proposal", "adoption", "implement"], batch: 5, busy: null },
    { kinds: ["replay"], batch: 1, busy: null },
  ];
  private timer: ReturnType<typeof setInterval> | null = null;
  private stopped = false;

  constructor(private readonly deps: {
    store: Gen5JobStore;
    projects: Gen5ProjectDirectory;
    handlers: Record<Gen5JobKind, Gen5JobHandler>;
    now: () => number;
    warn: (message: string, detail?: Record<string, unknown>) => void;
    intervalMs?: number;
  }) {}

  async start(): Promise<void> {
    const recovered = await this.deps.store.recoverRunning(this.deps.now());
    if (recovered > 0) this.deps.warn("gen5 jobs left running by the previous process were requeued", { count: recovered });
    this.timer = setInterval(() => this.tick(), this.deps.intervalMs ?? 5_000);
    this.timer.unref?.();
    this.tick();
  }

  /** 列ごとに、 走っていなければ期限の来たジョブを回す。 */
  tick(): void {
    if (this.stopped) return;
    for (const lane of this.lanes) {
      if (lane.busy) continue;
      lane.busy = this.drain(lane)
        .catch((error) => this.deps.warn("gen5 job lane failed", { error: error instanceof Error ? error.message : String(error) }))
        .finally(() => { lane.busy = null; });
    }
  }

  /** テストと停止のため: いま走っている列の終わりを待つ。 */
  async idle(): Promise<void> {
    await Promise.all(this.lanes.map((lane) => lane.busy));
  }

  async stop(): Promise<void> {
    this.stopped = true;
    if (this.timer) clearInterval(this.timer);
    this.controller.abort();
    await this.idle();
  }

  private async drain(lane: Lane): Promise<void> {
    const jobs = await this.deps.store.due(lane.kinds, this.deps.now(), lane.batch);
    for (const job of jobs) {
      if (this.stopped) return;
      await this.runOne(job);
    }
  }

  async runOne(job: Gen5Job): Promise<void> {
    const { store, now } = this.deps;
    if (!await store.claim(job.key, now())) return;
    const project = this.deps.projects.byCode(job.project_code);
    if (!project) {
      // 設定から外した: 回さずに終える (再び有効にしても古いジョブは走らせない)。
      await store.finish(job.key, "failed", now(), { last_error: "Gen5 が無効なプロジェクトです" });
      return;
    }
    let outcome: Gen5JobOutcome;
    try {
      outcome = await this.deps.handlers[job.kind](job, project, this.controller.signal);
    } catch (error) {
      // 予期しない失敗: 回数を数えて後でやり直す (理由は内部の短い文だけ)。
      outcome = { kind: "retry", reason: "unexpected_error", delayMs: 5 * 60_000, countAttempt: true };
      this.deps.warn("gen5 job threw", { key: job.key, kind: job.kind, error: error instanceof Error ? error.message : String(error) });
    }
    const at = now();
    if (outcome.kind === "retry") {
      await store.retry(job.key, at + outcome.delayMs, at, {
        attempts: job.attempts + (outcome.countAttempt ? 1 : 0),
        ...(outcome.payload !== undefined ? { payload: outcome.payload } : {}),
        last_error: outcome.reason,
      });
      return;
    }
    await store.finish(job.key, outcome.kind, at, {
      ...(outcome.payload !== undefined ? { payload: outcome.payload } : {}),
      last_error: outcome.kind === "failed" ? outcome.reason : null,
    });
  }
}
