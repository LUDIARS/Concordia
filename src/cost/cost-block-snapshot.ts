/**
 * 日次トークン予算の「止めているか」 を、 同期の判定 (dispatcher・rule engine などの毎回の確認) へ渡すための
 * 写し。
 *
 * 予算の状態は DB (cost_daily_usage) にあり、 DB は非同期の口越しにしか読めない (spec/design/db-port.md)。
 * 判定を呼ぶ側の多くは同期の関数なので、 ここで決まった間隔ごとに DB を読み直し、 最後に読んだ値を返す。
 * 加算はサンプラの周期 (2 分) ごとなので、 読み直しの間隔はそれより十分短くする。 API の応答のように
 * その場の値が要る所は、 写しではなく `CostUsageTracker.status()` を await する。
 *
 * 読み直しに失敗したら、 直前の値を持ち続ける (止めている状態を勝手に外さない)。
 *
 * SRP: 写しの保持と読み直しの周期だけ。 予算の判定そのものは CostUsageTracker。
 */

import type { CostBudgetStatus } from "./usage-tracker.js";

export const COST_BLOCK_REFRESH_MS = 15_000;

export interface CostBlockSnapshotDeps {
  readStatus: () => Promise<CostBudgetStatus>;
  log?: { warn: (msg: string) => void };
  intervalMs?: number;
}

export class CostBlockSnapshot {
  private last: CostBudgetStatus | null = null;
  private timer: ReturnType<typeof setInterval> | null = null;
  private inFlight: Promise<CostBudgetStatus | null> | null = null;

  constructor(private readonly deps: CostBlockSnapshotDeps) {}

  /** DB を読み直して写しを更新する。 重なって呼ばれたら、 走っている読み直しを待つ。 */
  refresh(): Promise<CostBudgetStatus | null> {
    if (this.inFlight) return this.inFlight;
    this.inFlight = this.deps.readStatus()
      .then((status) => {
        this.last = status;
        return status;
      })
      .catch((error: unknown) => {
        this.deps.log?.warn(`cost budget status refresh failed: ${(error as Error).message}`);
        return this.last;
      })
      .finally(() => {
        this.inFlight = null;
      });
    return this.inFlight;
  }

  /** 最後に読んだ値で、 予算を超えて止めているか。 まだ一度も読めていなければ false。 */
  isBlocked(): boolean {
    return this.last?.blocked ?? false;
  }

  /** 最後に読んだ値 (まだ無ければ null)。 */
  current(): CostBudgetStatus | null {
    return this.last;
  }

  start(): void {
    if (this.timer) return;
    this.timer = setInterval(() => { void this.refresh(); }, this.deps.intervalMs ?? COST_BLOCK_REFRESH_MS);
    this.timer.unref?.();
  }

  stop(): void {
    if (this.timer) clearInterval(this.timer);
    this.timer = null;
  }
}
