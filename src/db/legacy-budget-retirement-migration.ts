import type { NumberedMigration } from "./migrator.js";

/**
 * 旧の予算の仕組みを外した後に残る表と列と値を消す (spec/feature/org-key-budget.md §11 の B10・持ち主の判断 D5・D11)。
 *
 * - 旧の表 (チーム・個人の月次予算と知らせ、 名簿の倍率、 個人の AI 予算と報奨の台帳) を消す。 書き出しはしない (D11)。
 * - 子会社の行の旧の列 (日次の予算・個人の月間分の既定値・同時セッション上限) を消す。 同時セッション上限は
 *   組織キー予算の会社の段へ移した (D8)。
 * - バグ報告の報奨の列 (`bounty_reports.reward_*`・`bounty_events.reward_override_json`) は CHECK を持つので列は残し、
 *   値を空にする。 報奨の履歴 (`bounty_report_events` の `reward`) は消す。
 * - セッションの metadata から、 旧の予算の中断の印と、 委託で引き継いだ依頼者 (生の platform ID) を外す。
 * - 報奨の加算量の設定 (`personal_budget.reward.*`) を消す。
 */
export const legacyBudgetRetirementMigration: NumberedMigration = {
  version: 180,
  name: "retire-legacy-budgets",
  source: "drop usage_budgets / usage_budget_notices / usage_budget_role_multipliers / personal_budget_* and subsidiaries.{daily_token_budget,personal_monthly_token_budget,max_sessions}; clear bounty rewards; strip sessions.metadata budget_suspension / personal_budget_requester; delete personal_budget.reward.* settings (org-key-budget.md B10) v1",
  up(db) {
    db.exec(`
      DROP TABLE IF EXISTS usage_budget_notices;
      DROP TABLE IF EXISTS usage_budgets;
      DROP TABLE IF EXISTS usage_budget_role_multipliers;
      DROP TABLE IF EXISTS personal_budget_ledger;
      DROP TABLE IF EXISTS personal_budget_session_seen;
      DROP TABLE IF EXISTS personal_budget_monthly_usage;
      DROP TABLE IF EXISTS personal_budget_people;
    `);
    const columns = new Set((db.prepare("PRAGMA table_info(subsidiaries)").all() as Array<{ name: string }>).map((column) => column.name));
    for (const column of ["daily_token_budget", "personal_monthly_token_budget", "max_sessions"]) {
      if (columns.has(column)) db.exec(`ALTER TABLE subsidiaries DROP COLUMN ${column}`);
    }
    db.exec(`
      UPDATE bounty_reports SET reward_state = NULL, reward_note = NULL, reward_tokens = NULL
        WHERE reward_state IS NOT NULL OR reward_note IS NOT NULL OR reward_tokens IS NOT NULL;
      UPDATE bounty_events SET reward_override_json = NULL WHERE reward_override_json IS NOT NULL;
      DELETE FROM bounty_report_events WHERE kind = 'reward';
      UPDATE sessions SET metadata = json_remove(metadata, '$.budget_suspension', '$.personal_budget_requester')
        WHERE json_valid(metadata)
          AND (json_type(metadata, '$.budget_suspension') IS NOT NULL OR json_type(metadata, '$.personal_budget_requester') IS NOT NULL);
      DELETE FROM schema_meta WHERE key LIKE 'personal_budget.reward.%';
    `);
  },
};
