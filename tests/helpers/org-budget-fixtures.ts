/**
 * 組織キー予算のテストで使う設定の組み立て (テスト専用)。 状態を持たない関数だけを置く (vitest は isolate: false で動く)。
 */
import { budgetLimit, NO_LIMIT } from "../../src/org-budget/budget-amount.js";
import type { CompanyTierConfig, OrgTierConfig } from "../../src/org-budget/budget-limits.js";
import type { OrgBudgetVendor } from "../../src/org-budget/budget-tier.js";

export function orgConfig(overrides: Partial<OrgTierConfig> = {}, vendor: OrgBudgetVendor = "anthropic"): OrgTierConfig {
  return { vendor, day: NO_LIMIT, month: budgetLimit(100, null), reserveMicroUsd: 0, ...overrides };
}

export function companyConfig(companyId: string, overrides: Partial<CompanyTierConfig> = {}): CompanyTierConfig {
  return {
    companyId,
    day: NO_LIMIT,
    month: budgetLimit(50, null),
    verifiedPerson: null,
    newcomerPerson: null,
    session: null,
    maxSessions: null,
    maxSessionsPerPerson: null,
    maxNewRequestersPerDay: null,
    ...overrides,
  };
}
