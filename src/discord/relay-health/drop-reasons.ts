/**
 * Discord への配達が止まる理由の分類 (spec/feature/discord-relay-health.md §3)。
 *
 * 「想定内」は仕様どおりに流さないもの、「失敗」は流すはずだったのに止まったもの。
 * 失敗だけが警告ログに残る。 発言の本文はここへ渡さない。
 *
 * @implements CC-RLYH-01
 */

export const EXPECTED_DROP_REASONS = [
  "not_owned",
  "inactive_session",
  "not_relayable",
  "output_policy",
  "already_delivered",
  "chat_from_discord",
  "chat_policy",
] as const;

export const FAILURE_DROP_REASONS = [
  "no_layout",
  "session_unknown",
  "chat_row_missing",
  "channel_unresolved",
  "no_webhook",
  "webhook_timeout",
  "gateway_closed",
  "send_failed",
  "edit_failed",
  "dispatch_error",
] as const;

export type ExpectedDropReason = (typeof EXPECTED_DROP_REASONS)[number];
export type FailureDropReason = (typeof FAILURE_DROP_REASONS)[number];
export type RelayDropReason = ExpectedDropReason | FailureDropReason;

const FAILURE_SET: ReadonlySet<string> = new Set(FAILURE_DROP_REASONS);

export function isFailureDrop(reason: RelayDropReason): reason is FailureDropReason {
  return FAILURE_SET.has(reason);
}

/** どの入口で止まったか (集計と警告ログの手がかり)。 */
export type RelayDropPath = "route" | "session.message" | "chat.posted" | "webhook-pool";

export interface RelayDropEvent {
  sessionId: string | null;
  reason: RelayDropReason;
  path: RelayDropPath;
  /** session_messages.id か chat_messages.id。 本文ではない。 */
  messageId?: number | null;
  /** 失敗の要約 (HTTP の状態とエラーコードだけ。 本文や名前は入れない)。 */
  detail?: string | null;
}
