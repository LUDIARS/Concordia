/**
 * 組織キー予算の表と止めた依頼者の印の、 保存期間の掃除の手順 (spec/feature/org-key-budget.md §10.3、 spec/data/log-retention.md §7)。
 *
 * 期間は spec で決めた値で、 env では変えない (持ち主の判断「管理の記録の保存期間は 1 年」と §10.3 の表)。
 * 規約違反の印の期間だけは持ち主が変えられる値 (env `CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS`、 既定 365 日。 D12)。
 *
 * repo はまだ同期 (better-sqlite3) で書かれているので、 手順の口 (非同期) に合わせて包む。 repo を
 * 非同期の口へ移すとき (移行の C-5) に、 引数を DbPort に替える。
 *
 * SRP: 手順の一覧 (名前・期間・SQL の口) だけ。 SQL は各 repo、 繰り返しは retention-sweep。
 */
import type Database from "better-sqlite3";

import { ConsultRequesterBlocksRepo } from "../db/consult-requester-blocks-repo.js";
import { OrgBudgetAdminLogRepo } from "../db/org-budget-admin-log-repo.js";
import { OrgBudgetNoticesRepo } from "../db/org-budget-notices-repo.js";
import { OrgBudgetRetentionRepo } from "../db/org-budget-retention-repo.js";
import type { RetentionDbStep } from "./retention-sweep.js";

/** 管理の記録 (1 年)。 */
export const ORG_BUDGET_ADMIN_LOG_DAYS = 365;
/** 管理の記録の対象の人の印・知らせの記録・台帳・止めた記録・人の段の月・依頼者の行 (最後の使用から)・人のセッションの集計。 */
export const ORG_BUDGET_PERSON_MARK_DAYS = 180;
/** 日の集計 (全部の段)。 */
export const ORG_BUDGET_DAY_USAGE_DAYS = 35;
/** 会社・組織の段の月の集計 (13 か月 ≒ 396 日。 cutoff を含む月は残す)。 */
export const ORG_BUDGET_TIER_MONTH_USAGE_DAYS = 396;

export function orgBudgetRetentionSteps(db: Database.Database): RetentionDbStep[] {
  const adminLog = new OrgBudgetAdminLogRepo(db);
  const notices = new OrgBudgetNoticesRepo(db);
  const tables = new OrgBudgetRetentionRepo(db);
  // 期限での削除は HMAC を作らないので鍵は要らない。
  const blocks = new ConsultRequesterBlocksRepo(db, null);
  const mark = () => ORG_BUDGET_PERSON_MARK_DAYS;
  return [
    { name: "org-budget-admin-log", days: () => ORG_BUDGET_ADMIN_LOG_DAYS, run: async (cutoff, limit) => adminLog.purgeOlderThan(cutoff, limit) },
    { name: "org-budget-admin-log-targets", days: mark, run: async (cutoff, limit) => adminLog.redactPersonTargetsOlderThan(cutoff, limit) },
    { name: "org-budget-notices", days: mark, run: async (cutoff, limit) => notices.purgeOlderThan(cutoff, limit) },
    { name: "org-budget-ledger", days: mark, run: async (cutoff, limit) => tables.purgeLedgerOlderThan(cutoff, limit) },
    { name: "org-budget-refusals", days: mark, run: async (cutoff, limit) => tables.purgeRefusalsOlderThan(cutoff, limit) },
    { name: "org-budget-day-usage", days: () => ORG_BUDGET_DAY_USAGE_DAYS, run: async (cutoff, limit) => tables.purgeDayUsageBefore(cutoff, limit) },
    { name: "org-budget-person-month-usage", days: mark, run: async (cutoff, limit) => tables.purgePersonMonthUsageBefore(cutoff, limit) },
    { name: "org-budget-tier-month-usage", days: () => ORG_BUDGET_TIER_MONTH_USAGE_DAYS, run: async (cutoff, limit) => tables.purgeTierMonthUsageBefore(cutoff, limit) },
    { name: "org-budget-session-usage", days: mark, run: async (cutoff, limit) => tables.purgeSessionUsageOlderThan(cutoff, limit) },
    { name: "org-budget-people", days: mark, run: async (cutoff, limit) => tables.purgeInactivePeople(cutoff, limit) },
    { name: "consult-policy-violation-blocks", days: (p) => p.policyViolationBlockDays, run: async (cutoff, limit) => blocks.purgePolicyViolationsOlderThan(cutoff, limit) },
  ];
}
