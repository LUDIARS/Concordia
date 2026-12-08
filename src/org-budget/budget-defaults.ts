/**
 * 組織キー予算の初期値 (spec §5.4、 持ち主の判断 D4 と「値」の行)。 WebUI で変えた値 (保存の行) がこれより優先する。
 * 組織の段と子会社の会社の段には初期値を持たない (CC-OKB-INV-03: 持ち主が入れるまで組織キーでは呼ばない)。
 *
 * @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §5.4
 */
import { budgetLimit, type BudgetLimit } from "./budget-amount.js";

export interface PersonLimitDefaults {
  day: BudgetLimit;
  month: BudgetLimit;
}

export const ORG_BUDGET_DEFAULTS = Object.freeze({
  /** 持ち主が確かめた人の既定: 日 5 USD・50 回、 月 30 USD・300 回。 */
  verifiedPerson: Object.freeze<PersonLimitDefaults>({ day: budgetLimit(5, 50), month: budgetLimit(30, 300) }),
  /** 新しい依頼者の低い既定: 日 1 USD・10 回、 月 5 USD・50 回。 */
  newcomerPerson: Object.freeze<PersonLimitDefaults>({ day: budgetLimit(1, 10), month: budgetLimit(5, 50) }),
  /** 1 セッション: 3 USD・30 回。 */
  session: budgetLimit(3, 30),
  /** 人ごとの同時セッション数。 */
  maxSessionsPerPerson: 2,
  /** 会社ごとの「1 日に新しく作る依頼者」。 */
  maxNewRequestersPerDay: Object.freeze({ subsidiary: 10, headOffice: 20 }),
  /** 持ち主への知らせのしきい値 (会社・組織の段の 80% と 100%)。 */
  noticeThresholds: Object.freeze([0.8, 1]) as readonly number[],
  /** 予約の期限。 応答が得られなかった予約は、 期限を過ぎたら見積もり額のまま台帳へ移す (§6.2 の 5)。 */
  reservationTtlMs: 30 * 60_000,
});
