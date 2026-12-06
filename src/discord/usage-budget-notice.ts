/**
 * 予算切れで起動を断ったときに本人へ返す文面を取り出す。
 *
 * 月次予算の 80% / 100% の知らせを Discord へ届ける経路 (旧 SPEC-USAGE-BUDGET-NOTICE) は撤去した。
 * 残量・費用は Discord/Slack に投稿せず、 Concordia の WebUI で見る (neco 決定 2026-12-06)。
 */

/** admin spawn が予算切れで断ったときのエラーから、 本人に見せる文面を取り出す。 */
export function budgetRefusalText(error: string): string | null {
  const prefix = "budget_exhausted: ";
  return error.startsWith(prefix) ? error.slice(prefix.length) : null;
}
