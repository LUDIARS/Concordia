/**
 * 進捗と状態を Discord の投稿にしない (spec/feature/discord-progress-status-silence.md)。
 * 部署の出力方針が on でも、モニターの更新間隔が正でも、この停止が優先する。
 *
 * @implements CC-PROGRESS-STATUS-02
 */

export const PROGRESS_STATUS_DROP_REASON = "progress_status";

/** Discord へ進捗・状態の本文を配達するか。質問・エラー・添付・Slack の作業中は対象外。 */
export function deliverProgressStatusToDiscord(): boolean {
  return false;
}

/** concordia-monitor の定期更新間隔 (分)。停止中は設定値が正でも 0。 */
export function monitorRefreshMinutes(configuredMinutes: number): number {
  return deliverProgressStatusToDiscord() ? configuredMinutes : 0;
}
