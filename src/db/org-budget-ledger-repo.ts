/**
 * 組織キー予算の予約の行 (org_budget_reservations) と台帳 (org_budget_ledger) の読み書き。 本文は持たない。
 * 予約・精算・期限切れと同じトランザクションの中で呼ぶ (自分ではトランザクションを張らない)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.2・§10.1
 */
import { dialectOf } from "./port/dialect.js";
import type { OrgKeyCallUsage } from "../org-budget/budget-settlement.js";
import type { OrgBudgetLaunchKind } from "../org-budget/budget-tier.js";
import type { CellSource } from "../org-budget/budget-usage-cells.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface OrgBudgetReservationRow {
  id: string;
  created_at: number;
  expires_at: number;
  session_id: string | null;
  launch_kind: OrgBudgetLaunchKind;
  vendor: string;
  model: string;
  org_tier: string;
  company_tier: string;
  subject_tier: string;
  day_key: string;
  month_key: string;
  micro_usd: number;
  turns: number;
  price_version: string;
  requester_hmac: string | null;
  requester_key_version: number | null;
}

export interface OrgBudgetLedgerRow extends Omit<OrgBudgetReservationRow, "created_at" | "expires_at" | "micro_usd" | "turns"> {
  at: number;
  reserved_at: number;
  input_tokens: number;
  cache_read_tokens: number;
  cache_write_5m_tokens: number;
  cache_write_1h_tokens: number;
  output_tokens: number;
  web_search_requests: number;
  web_fetch_requests: number;
  micro_usd: number;
  turns: number;
  reserved_micro_usd: number;
  estimated: number;
}

/** 行から集計の升目を決める項目を取り出す。 */
export function cellSourceOf(row: Pick<OrgBudgetReservationRow, "org_tier" | "company_tier" | "subject_tier" | "day_key" | "month_key" | "session_id">): CellSource {
  return { orgTier: row.org_tier, companyTier: row.company_tier, subjectTier: row.subject_tier, dayKey: row.day_key, monthKey: row.month_key, sessionId: row.session_id };
}

export class OrgBudgetLedgerRepo {
  constructor(private readonly db: DbQueryable) {}

  async insertReservation(row: OrgBudgetReservationRow): Promise<void> {
    await this.db.exec(`
      INSERT INTO org_budget_reservations (id, created_at, expires_at, session_id, launch_kind, vendor, model, org_tier, company_tier, subject_tier,
        day_key, month_key, micro_usd, turns, price_version, requester_hmac, requester_key_version)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `, [
      row.id, row.created_at, row.expires_at, row.session_id, row.launch_kind, row.vendor, row.model, row.org_tier, row.company_tier, row.subject_tier,
      row.day_key, row.month_key, row.micro_usd, row.turns, row.price_version, row.requester_hmac, row.requester_key_version,
    ]);
  }

  async getReservation(id: string): Promise<OrgBudgetReservationRow | null> {
    return await queryOne<OrgBudgetReservationRow>(this.db, `SELECT * FROM org_budget_reservations WHERE id = ?`, [id]);
  }

  async deleteReservation(id: string): Promise<void> {
    await this.db.exec(`DELETE FROM org_budget_reservations WHERE id = ?`, [id]);
  }

  async expiredReservations(nowMs: number): Promise<OrgBudgetReservationRow[]> {
    return await this.db.query<OrgBudgetReservationRow>(`SELECT * FROM org_budget_reservations WHERE expires_at <= ? ORDER BY expires_at, id`, [nowMs]);
  }

  /** 照合の対象の予約 (月の鍵が sinceMonth から後)。 */
  async reservationsSince(sinceMonth: string): Promise<OrgBudgetReservationRow[]> {
    return await this.db.query<OrgBudgetReservationRow>(`SELECT * FROM org_budget_reservations WHERE month_key >= ?`, [sinceMonth]);
  }

  /** 予約を台帳の 1 行にする (精算・期限切れ)。 */
  async insertLedger(input: {
    reservation: OrgBudgetReservationRow;
    atMs: number;
    model: string;
    usage: OrgKeyCallUsage | null;
    microUsd: number;
    turns: number;
    priceVersion: string;
    estimated: boolean;
  }): Promise<void> {
    const { reservation: r, usage } = input;
    await this.db.exec(`
      INSERT INTO org_budget_ledger (id, at, reserved_at, session_id, launch_kind, vendor, model, org_tier, company_tier, subject_tier,
        day_key, month_key, input_tokens, cache_read_tokens, cache_write_5m_tokens, cache_write_1h_tokens, output_tokens,
        web_search_requests, web_fetch_requests, micro_usd, turns, reserved_micro_usd, price_version, estimated, requester_hmac, requester_key_version)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    `, [
      r.id, input.atMs, r.created_at, r.session_id, r.launch_kind, r.vendor, input.model, r.org_tier, r.company_tier, r.subject_tier,
      r.day_key, r.month_key, usage?.inputTokens ?? 0, usage?.cacheReadTokens ?? 0, usage?.cacheWrite5mTokens ?? 0, usage?.cacheWrite1hTokens ?? 0,
      usage?.outputTokens ?? 0, usage?.webSearchRequests ?? 0, usage?.webFetchRequests ?? 0, input.microUsd, input.turns, r.micro_usd,
      input.priceVersion, input.estimated ? 1 : 0, r.requester_hmac, r.requester_key_version,
    ]);
  }

  /** sinceMonth より前の台帳の行のうち、 渡したセッションのもの (セッションの升目を全部の行から作り直すため)。 */
  async ledgerForSessionsBefore(sessionIds: readonly string[], sinceMonth: string): Promise<OrgBudgetLedgerRow[]> {
    if (sessionIds.length === 0) return [];
    return await this.db.query<OrgBudgetLedgerRow>(`
      SELECT * FROM org_budget_ledger WHERE month_key < ? AND session_id IN (${dialectOf(this.db).jsonEachText()})
    `, [sinceMonth, JSON.stringify(sessionIds)]);
  }

  async getLedger(id: string): Promise<OrgBudgetLedgerRow | null> {
    return await queryOne<OrgBudgetLedgerRow>(this.db, `SELECT * FROM org_budget_ledger WHERE id = ?`, [id]);
  }

  /** 照合の対象の台帳の行 (月の鍵が sinceMonth から後)。 */
  async ledgerSince(sinceMonth: string): Promise<OrgBudgetLedgerRow[]> {
    return await this.db.query<OrgBudgetLedgerRow>(`SELECT * FROM org_budget_ledger WHERE month_key >= ?`, [sinceMonth]);
  }
}
