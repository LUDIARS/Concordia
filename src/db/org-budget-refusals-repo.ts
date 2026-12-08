/**
 * 組織キー予算で止めた記録 (org_budget_refusals)。 本文と数値は持たない。 同じ依頼者・同じ理由・同じ段階は 1 時間に 1 行にまとめ、 件数を数える。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §6.4
 */
import type Database from "better-sqlite3";
import { refusalBucketStartMs } from "../org-budget/budget-period.js";
import type { OrgBudgetRefusalReason } from "../org-budget/budget-refusal.js";

export interface OrgBudgetRefusalRow {
  id: number;
  bucket_start: number;
  reason: OrgBudgetRefusalReason;
  stage: "launch" | "call";
  tier_key: string | null;
  company_id: string | null;
  requester_hmac: string;
  session_id: string | null;
  count: number;
  first_at: number;
  last_at: number;
}

export class OrgBudgetRefusalsRepo {
  constructor(private readonly db: Database.Database) {}

  record(input: {
    nowMs: number;
    reason: OrgBudgetRefusalReason;
    stage: "launch" | "call";
    tierKey: string | null;
    companyId: string | null;
    requesterHmac: string | null;
    sessionId: string | null;
  }): void {
    this.db.prepare(`
      INSERT INTO org_budget_refusals (bucket_start, reason, stage, tier_key, company_id, requester_hmac, session_id, count, first_at, last_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?, ?)
      ON CONFLICT(bucket_start, reason, stage, requester_hmac) DO UPDATE SET
        count = count + 1, last_at = excluded.last_at, tier_key = excluded.tier_key, session_id = excluded.session_id
    `).run(refusalBucketStartMs(input.nowMs), input.reason, input.stage, input.tierKey, input.companyId, input.requesterHmac ?? "",
      input.sessionId, input.nowMs, input.nowMs);
  }

  list(limit = 200): OrgBudgetRefusalRow[] {
    return this.db.prepare(`SELECT * FROM org_budget_refusals ORDER BY last_at DESC, id DESC LIMIT ?`).all(limit) as OrgBudgetRefusalRow[];
  }
}
