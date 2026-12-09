/**
 * Provider usage-limit percentage samples.
 *
 * Rows are sampled periodically from provider rate-limit telemetry, not from
 * token totals. Percent fields are "used" percentages in the 0..100 range.
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。
 */

import type { DbPort, DbQueryable } from "./port/types.js";

export interface CostLimitSampleInput {
  ts: number;
  provider: string;
  plan: string | null;
  used_5h_pct: number | null;
  used_weekly_pct: number | null;
  reset_5h_at: number | null;
  reset_weekly_at: number | null;
}

export interface CostLimitSampleRow extends CostLimitSampleInput {
  id: number;
}

const INSERT_SQL = `INSERT INTO cost_limit_samples
  (ts, provider, plan, used_5h_pct, used_weekly_pct, reset_5h_at, reset_weekly_at)
VALUES (?, ?, ?, ?, ?, ?, ?)`;

function insertParams(s: CostLimitSampleInput): Array<string | number | null> {
  return [
    Math.floor(s.ts),
    s.provider,
    s.plan,
    pctOrNull(s.used_5h_pct),
    pctOrNull(s.used_weekly_pct),
    s.reset_5h_at === null ? null : Math.floor(s.reset_5h_at),
    s.reset_weekly_at === null ? null : Math.floor(s.reset_weekly_at),
  ];
}

export class CostLimitSamplesRepo {
  constructor(private readonly db: DbPort) {}

  async insert(s: CostLimitSampleInput): Promise<void> {
    await this.db.exec(INSERT_SQL, insertParams(s));
  }

  /** 1 周期分を 1 つのトランザクションで記録する。 */
  async insertMany(samples: CostLimitSampleInput[]): Promise<void> {
    if (samples.length === 0) return;
    await this.db.transaction(async (tx: DbQueryable) => {
      for (const s of samples) await tx.exec(INSERT_SQL, insertParams(s));
    });
  }

  async listSince(sinceSec: number): Promise<CostLimitSampleRow[]> {
    return this.db.query<CostLimitSampleRow>(
      `SELECT id, ts, provider, plan, used_5h_pct, used_weekly_pct, reset_5h_at, reset_weekly_at
         FROM cost_limit_samples WHERE ts >= ? ORDER BY ts ASC`,
      [Math.floor(sinceSec)],
    );
  }

  async listLatestByProvider(): Promise<CostLimitSampleRow[]> {
    return this.db.query<CostLimitSampleRow>(
      `SELECT id, ts, provider, plan, used_5h_pct, used_weekly_pct, reset_5h_at, reset_weekly_at
         FROM cost_limit_samples
        WHERE id IN (
          SELECT MAX(id) FROM cost_limit_samples GROUP BY provider
        )
        ORDER BY provider ASC`,
    );
  }

  async pruneOlderThan(cutoffSec: number): Promise<number> {
    const r = await this.db.exec(`DELETE FROM cost_limit_samples WHERE ts < ?`, [Math.floor(cutoffSec)]);
    return r.changes;
  }
}

function pctOrNull(v: number | null): number | null {
  if (v === null || !Number.isFinite(v)) return null;
  return Math.max(0, Math.min(100, v));
}
