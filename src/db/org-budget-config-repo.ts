/**
 * 組織キー予算の設定の行 (org_budget_limits・org_budget_people の上限に関わる項目・org_budget_switches) の読み書き。
 * 値の検証 (validateBudgetConfig) と判定は呼び出し側の純関数が行い、 ここは行と設定の型の変換だけをする。
 *
 * - 組織の段: `org:<vendor>` の行 (日・月・取り置き)。 会社の段: `company:<id>` の行 (日・月・人の既定・セッション・数の上限)。
 *   人の上書き: `person:<id>` の行 (日・月・セッション。 `*_set` が 0 の項目は既定を使う)。 Cc 自身: `self` の行。
 * - 停止スイッチ: org_budget_switches の `stop` の行。
 *
 * 口 (DbQueryable) の上で読み書きする。 予約・管理の書き込みのトランザクションの中から呼ぶときは、 その tx で作る。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.1・§10.1
 */
import type { BudgetLimit } from "../org-budget/budget-amount.js";
import type { PersonLimitDefaults } from "../org-budget/budget-defaults.js";
import type { CompanyTierConfig, OrgTierConfig, PersonBudgetConfig, PersonLimitOverride, SelfTierConfig } from "../org-budget/budget-limits.js";
import { budgetTierKey, type OrgBudgetVendor } from "../org-budget/budget-tier.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

interface LimitsRow {
  tier_key: string;
  day_set: number; day_micro_usd: number | null; day_turns: number | null;
  month_set: number; month_micro_usd: number | null; month_turns: number | null;
  session_set: number; session_micro_usd: number | null; session_turns: number | null;
  reserve_micro_usd: number | null;
  verified_set: number; verified_day_micro_usd: number | null; verified_day_turns: number | null;
  verified_month_micro_usd: number | null; verified_month_turns: number | null;
  newcomer_set: number; newcomer_day_micro_usd: number | null; newcomer_day_turns: number | null;
  newcomer_month_micro_usd: number | null; newcomer_month_turns: number | null;
  max_sessions: number | null; max_sessions_per_person: number | null; max_new_requesters_per_day: number | null;
}

const COLUMNS = [
  "day_set", "day_micro_usd", "day_turns", "month_set", "month_micro_usd", "month_turns",
  "session_set", "session_micro_usd", "session_turns", "reserve_micro_usd",
  "verified_set", "verified_day_micro_usd", "verified_day_turns", "verified_month_micro_usd", "verified_month_turns",
  "newcomer_set", "newcomer_day_micro_usd", "newcomer_day_turns", "newcomer_month_micro_usd", "newcomer_month_turns",
  "max_sessions", "max_sessions_per_person", "max_new_requesters_per_day",
] as const;
type Column = (typeof COLUMNS)[number];
type RowValues = Partial<Record<Column, number | null>>;

const limit = (microUsd: number | null, turns: number | null): BudgetLimit => ({ microUsd, turns });

function limitColumns(prefix: "day" | "month" | "session", value: BudgetLimit | undefined | null): RowValues {
  if (!value) return { [`${prefix}_set`]: 0, [`${prefix}_micro_usd`]: null, [`${prefix}_turns`]: null } as RowValues;
  return { [`${prefix}_set`]: 1, [`${prefix}_micro_usd`]: value.microUsd, [`${prefix}_turns`]: value.turns } as RowValues;
}

function defaultsColumns(prefix: "verified" | "newcomer", value: PersonLimitDefaults | null): RowValues {
  return {
    [`${prefix}_set`]: value ? 1 : 0,
    [`${prefix}_day_micro_usd`]: value?.day.microUsd ?? null,
    [`${prefix}_day_turns`]: value?.day.turns ?? null,
    [`${prefix}_month_micro_usd`]: value?.month.microUsd ?? null,
    [`${prefix}_month_turns`]: value?.month.turns ?? null,
  } as RowValues;
}

function defaultsOf(row: LimitsRow, prefix: "verified" | "newcomer"): PersonLimitDefaults | null {
  if (!row[`${prefix}_set`]) return null;
  return {
    day: limit(row[`${prefix}_day_micro_usd`], row[`${prefix}_day_turns`]),
    month: limit(row[`${prefix}_month_micro_usd`], row[`${prefix}_month_turns`]),
  };
}

export const STOP_SWITCH = "stop";

export class OrgBudgetConfigRepo {
  constructor(private readonly db: DbQueryable) {}

  private async row(tierKey: string): Promise<LimitsRow | null> {
    return await queryOne<LimitsRow>(this.db, `SELECT * FROM org_budget_limits WHERE tier_key = ?`, [tierKey]);
  }

  private async write(tierKey: string, values: RowValues, nowMs: number): Promise<void> {
    const full = COLUMNS.map((column) => values[column] ?? (column.endsWith("_set") ? 0 : null));
    await this.db.exec(`
      INSERT INTO org_budget_limits (tier_key, ${COLUMNS.join(", ")}, updated_at)
      VALUES (?, ${COLUMNS.map(() => "?").join(", ")}, ?)
      ON CONFLICT(tier_key) DO UPDATE SET ${COLUMNS.map((column) => `${column} = excluded.${column}`).join(", ")}, updated_at = excluded.updated_at
    `, [tierKey, ...full, nowMs]);
  }

  async getOrg(vendor: OrgBudgetVendor): Promise<OrgTierConfig | null> {
    const row = await this.row(budgetTierKey({ kind: "org", vendor }));
    if (!row) return null;
    return { vendor, day: limit(row.day_micro_usd, row.day_turns), month: limit(row.month_micro_usd, row.month_turns), reserveMicroUsd: row.reserve_micro_usd ?? 0 };
  }

  async putOrg(config: OrgTierConfig, nowMs: number): Promise<void> {
    await this.write(budgetTierKey({ kind: "org", vendor: config.vendor }), {
      ...limitColumns("day", config.day), ...limitColumns("month", config.month), reserve_micro_usd: config.reserveMicroUsd,
    }, nowMs);
  }

  async getCompany(companyId: string): Promise<CompanyTierConfig | null> {
    const row = await this.row(budgetTierKey({ kind: "company", companyId }));
    return row ? companyOf(companyId, row) : null;
  }

  async listCompanies(): Promise<CompanyTierConfig[]> {
    const rows = await this.db.query<LimitsRow>(`SELECT * FROM org_budget_limits WHERE tier_key LIKE 'company:%' ORDER BY tier_key`);
    return rows.map((row) => companyOf(row.tier_key.slice("company:".length), row));
  }

  async putCompany(config: CompanyTierConfig, nowMs: number): Promise<void> {
    await this.write(budgetTierKey({ kind: "company", companyId: config.companyId }), {
      ...limitColumns("day", config.day), ...limitColumns("month", config.month), ...limitColumns("session", config.session),
      ...defaultsColumns("verified", config.verifiedPerson), ...defaultsColumns("newcomer", config.newcomerPerson),
      max_sessions: config.maxSessions, max_sessions_per_person: config.maxSessionsPerPerson, max_new_requesters_per_day: config.maxNewRequestersPerDay,
    }, nowMs);
  }

  async getSelf(): Promise<SelfTierConfig | null> {
    const row = await this.row(budgetTierKey({ kind: "self" }));
    return row ? { day: limit(row.day_micro_usd, row.day_turns), month: limit(row.month_micro_usd, row.month_turns) } : null;
  }

  async putSelf(config: SelfTierConfig, nowMs: number): Promise<void> {
    await this.write(budgetTierKey({ kind: "self" }), { ...limitColumns("day", config.day), ...limitColumns("month", config.month) }, nowMs);
  }

  /** 依頼者の行と人ごとの上書き。 行が無ければ null。 */
  async getPerson(personId: string): Promise<PersonBudgetConfig | null> {
    const person = await queryOne<{ id: string; company_id: string; verified: number }>(
      this.db, `SELECT id, company_id, verified FROM org_budget_people WHERE id = ?`, [personId]);
    if (!person) return null;
    const row = await this.row(budgetTierKey({ kind: "person", personId }));
    let override: PersonLimitOverride | null = null;
    if (row && (row.day_set || row.month_set || row.session_set)) {
      override = {
        ...(row.day_set ? { day: limit(row.day_micro_usd, row.day_turns) } : {}),
        ...(row.month_set ? { month: limit(row.month_micro_usd, row.month_turns) } : {}),
        ...(row.session_set ? { session: limit(row.session_micro_usd, row.session_turns) } : {}),
      };
    }
    return { personId: person.id, companyId: person.company_id, verified: person.verified === 1, override };
  }

  /** 人ごとの上書き (null で消す)。 */
  async putPersonOverride(personId: string, override: PersonLimitOverride | null, nowMs: number): Promise<void> {
    const tierKey = budgetTierKey({ kind: "person", personId });
    if (!override) {
      await this.db.exec(`DELETE FROM org_budget_limits WHERE tier_key = ?`, [tierKey]);
      return;
    }
    await this.write(tierKey, { ...limitColumns("day", override.day), ...limitColumns("month", override.month), ...limitColumns("session", override.session) }, nowMs);
  }

  async setVerified(personId: string, verified: boolean): Promise<boolean> {
    return (await this.db.exec(`UPDATE org_budget_people SET verified = ? WHERE id = ?`, [verified ? 1 : 0, personId])).changes > 0;
  }

  async isStopped(): Promise<boolean> {
    const row = await queryOne<{ enabled: number }>(this.db, `SELECT enabled FROM org_budget_switches WHERE name = ?`, [STOP_SWITCH]);
    return row?.enabled === 1;
  }

  /** 停止スイッチの行 (管理の画面の表示)。 */
  async stopSwitch(): Promise<{ stopped: boolean; reason: string; updatedAt: number | null }> {
    const row = await queryOne<{ enabled: number; reason: string; updated_at: number }>(
      this.db, `SELECT enabled, reason, updated_at FROM org_budget_switches WHERE name = ?`, [STOP_SWITCH]);
    return { stopped: row?.enabled === 1, reason: row?.reason ?? "", updatedAt: row?.updated_at ?? null };
  }

  async setStopped(stopped: boolean, reason: string, nowMs: number): Promise<void> {
    await this.db.exec(`
      INSERT INTO org_budget_switches (name, enabled, reason, updated_at) VALUES (?, ?, ?, ?)
      ON CONFLICT(name) DO UPDATE SET enabled = excluded.enabled, reason = excluded.reason, updated_at = excluded.updated_at
    `, [STOP_SWITCH, stopped ? 1 : 0, reason, nowMs]);
  }
}

function companyOf(companyId: string, row: LimitsRow): CompanyTierConfig {
  return {
    companyId,
    day: limit(row.day_micro_usd, row.day_turns),
    month: limit(row.month_micro_usd, row.month_turns),
    verifiedPerson: defaultsOf(row, "verified"),
    newcomerPerson: defaultsOf(row, "newcomer"),
    session: row.session_set ? limit(row.session_micro_usd, row.session_turns) : null,
    maxSessions: row.max_sessions,
    maxSessionsPerPerson: row.max_sessions_per_person,
    maxNewRequestersPerDay: row.max_new_requesters_per_day,
  };
}
