/**
 * 段・期間ごとの集計 (org_budget_usage) の読み書き。 予約・精算と同じトランザクションの中で呼ぶ (自分ではトランザクションを張らない)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.3
 */
import type Database from "better-sqlite3";
import type { BudgetAmount } from "../org-budget/budget-amount.js";
import type { UsageCell } from "../org-budget/budget-usage-cells.js";

export interface UsageCellTotals {
  settled: BudgetAmount;
  reserved: BudgetAmount;
}

interface UsageRow {
  tier_key: string;
  period_kind: UsageCell["periodKind"];
  period_key: string;
  settled_micro_usd: number;
  settled_turns: number;
  reserved_micro_usd: number;
  reserved_turns: number;
}

const ZERO: UsageCellTotals = { settled: { microUsd: 0, turns: 0 }, reserved: { microUsd: 0, turns: 0 } };

function totalsOf(row: UsageRow): UsageCellTotals {
  return {
    settled: { microUsd: row.settled_micro_usd, turns: row.settled_turns },
    reserved: { microUsd: row.reserved_micro_usd, turns: row.reserved_turns },
  };
}

export class OrgBudgetUsageRepo {
  constructor(private readonly db: Database.Database) {}

  get(cell: UsageCell): UsageCellTotals {
    const row = this.db.prepare(`SELECT * FROM org_budget_usage WHERE tier_key = ? AND period_kind = ? AND period_key = ?`)
      .get(cell.tierKey, cell.periodKind, cell.periodKey) as UsageRow | undefined;
    return row ? totalsOf(row) : ZERO;
  }

  /** 精算済み + 予約中。 */
  used(cell: UsageCell): BudgetAmount {
    const totals = this.get(cell);
    return { microUsd: totals.settled.microUsd + totals.reserved.microUsd, turns: totals.settled.turns + totals.reserved.turns };
  }

  /** 升目に差分を足す (予約: reserved を増やす、 精算: reserved を減らして settled を増やす)。 */
  apply(cells: readonly UsageCell[], delta: UsageCellTotals, nowMs: number): void {
    const statement = this.db.prepare(`
      INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns, updated_at)
      VALUES (@tier, @kind, @key, @sm, @st, @rm, @rt, @now)
      ON CONFLICT(tier_key, period_kind, period_key) DO UPDATE SET
        settled_micro_usd = settled_micro_usd + excluded.settled_micro_usd,
        settled_turns = settled_turns + excluded.settled_turns,
        reserved_micro_usd = reserved_micro_usd + excluded.reserved_micro_usd,
        reserved_turns = reserved_turns + excluded.reserved_turns,
        updated_at = excluded.updated_at
    `);
    for (const cell of cells) {
      statement.run({
        tier: cell.tierKey, kind: cell.periodKind, key: cell.periodKey,
        sm: delta.settled.microUsd, st: delta.settled.turns, rm: delta.reserved.microUsd, rt: delta.reserved.turns, now: nowMs,
      });
    }
  }

  /** 照合の対象の升目 (日・月は sinceDay / sinceMonth から後。 セッションは渡された鍵だけ)。 */
  listForReconcile(sinceDay: string, sinceMonth: string, sessionKeys: readonly string[]): Array<UsageCell & UsageCellTotals> {
    const rows = this.db.prepare(`
      SELECT * FROM org_budget_usage
       WHERE (period_kind = 'day' AND period_key >= ?) OR (period_kind = 'month' AND period_key >= ?)
          OR (period_kind = 'session' AND period_key IN (SELECT value FROM json_each(?)))
    `).all(sinceDay, sinceMonth, JSON.stringify(sessionKeys)) as UsageRow[];
    return rows.map((row) => ({ tierKey: row.tier_key, periodKind: row.period_kind, periodKey: row.period_key, ...totalsOf(row) }));
  }

  /** 升目を照合した値で置き換える。 */
  overwrite(cell: UsageCell, totals: UsageCellTotals, nowMs: number): void {
    this.db.prepare(`
      INSERT INTO org_budget_usage (tier_key, period_kind, period_key, settled_micro_usd, settled_turns, reserved_micro_usd, reserved_turns, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?)
      ON CONFLICT(tier_key, period_kind, period_key) DO UPDATE SET
        settled_micro_usd = excluded.settled_micro_usd, settled_turns = excluded.settled_turns,
        reserved_micro_usd = excluded.reserved_micro_usd, reserved_turns = excluded.reserved_turns, updated_at = excluded.updated_at
    `).run(cell.tierKey, cell.periodKind, cell.periodKey, totals.settled.microUsd, totals.settled.turns, totals.reserved.microUsd, totals.reserved.turns, nowMs);
  }
}
