/**
 * 人の発言・プロンプトを含む保管庫ごとの保存期間 (spec/data/log-retention.md §2)。
 *
 * 既定は「本文を含むものは 30 日、メタデータだけの監査は 180 日」。ログ系テーブル
 * (transcript_logs / session_messages / rules_log / session_stats) の 7 日は従来どおり
 * bootstrap が別に持つ (DB の肥大対策で決めた値で、ここの 30 日より短いので本文の上限を破らない)。
 *
 * SRP: 期間の既定と env からの解決だけ (純関数)。何を消すかは retention-sweep、どう消すかは各 adapter。
 */

export interface RetentionPolicy {
  /** 刈ったログ行の zip (log-archive/*.zip)。中身は本文を含む。 */
  readonly logArchiveDays: number;
  /** Discord チャンネル全文アーカイブ (logs/channel-archives/*.md)。 */
  readonly channelArchiveDays: number;
  /**
   * 人の発言・依頼文を含む本文 (chat_messages の全行、 conversation_inputs、 委託の初回指示と
   * delegation-prompts/*.md、 subsidiary_requests、 閉じた個別相談の受付、 ナレッジ検索の質問、
   * リアクション、 連携キュー)。 期限で本文だけ消し、 行 (メタデータ) は残す。
   */
  readonly humanMessageBodyDays: number;
  /** 届け終えた conversation_inputs の本文。 再送に使わないので、 本文の期限より早く消す。 */
  readonly deliveredInputBodyDays: number;
  /** 本文を消したあとの行に残る platform の ID (発言者・メッセージ) と、 消去の実行記録。 */
  readonly personalMetadataDays: number;
  /** 単発呼び出しのプロンプト本文 (cost_one_shot_calls.prompt)。期限で本文だけ消す。 */
  readonly oneShotPromptDays: number;
  /** 単発呼び出しの記録そのもの (本文を消したあとのメタデータ)。期限で行を消す。 */
  readonly oneShotAuditDays: number;
  /**
   * 規約違反で止めた依頼者の印 (HMAC と理由の種類) を、 止めた日から残す日数。 人ごとの削除の後も残す例外
   * (spec/feature/org-key-budget.md §10.3・持ち主の判断 D12)。
   */
  readonly policyViolationBlockDays: number;
}

export const DEFAULT_RETENTION_POLICY: RetentionPolicy = {
  logArchiveDays: 30,
  channelArchiveDays: 30,
  humanMessageBodyDays: 30,
  deliveredInputBodyDays: 3,
  personalMetadataDays: 180,
  oneShotPromptDays: 30,
  oneShotAuditDays: 180,
  policyViolationBlockDays: 365,
};

/** env 名と既定値の対応。spec の表と同じ並び。 */
export const RETENTION_ENV: Readonly<Record<keyof RetentionPolicy, string>> = {
  logArchiveDays: "CONCORDIA_LOG_ARCHIVE_RETENTION_DAYS",
  channelArchiveDays: "CONCORDIA_CHANNEL_ARCHIVE_RETENTION_DAYS",
  humanMessageBodyDays: "CONCORDIA_HUMAN_MESSAGE_BODY_RETENTION_DAYS",
  deliveredInputBodyDays: "CONCORDIA_DELIVERED_INPUT_BODY_RETENTION_DAYS",
  personalMetadataDays: "CONCORDIA_PERSONAL_METADATA_RETENTION_DAYS",
  oneShotPromptDays: "CONCORDIA_ONE_SHOT_PROMPT_RETENTION_DAYS",
  oneShotAuditDays: "CONCORDIA_ONE_SHOT_AUDIT_RETENTION_DAYS",
  policyViolationBlockDays: "CONCORDIA_POLICY_VIOLATION_BLOCK_RETENTION_DAYS",
};

export class RetentionPolicyError extends Error {}

/**
 * env から保存期間を解決する。未設定・空は既定値。正の整数でない値は設定の誤りとして投げる
 * (黙って既定に戻すと、短くしたつもりの期間が効かないまま気付けない — RULE_CODE §7.1)。
 * 監査の期間がプロンプト本文の期間より短いと、本文を消す前に行が消えて期間の意味が崩れるので、それも誤りにする。
 */
export function resolveRetentionPolicy(env: Readonly<Record<string, string | undefined>>): RetentionPolicy {
  const resolved = { ...DEFAULT_RETENTION_POLICY } as { -readonly [K in keyof RetentionPolicy]: number };
  for (const key of Object.keys(RETENTION_ENV) as Array<keyof RetentionPolicy>) {
    const name = RETENTION_ENV[key];
    const raw = env[name]?.trim();
    if (!raw) continue;
    if (!/^\d+$/.test(raw) || Number(raw) <= 0) {
      throw new RetentionPolicyError(`${name} must be a positive integer (days): ${raw}`);
    }
    resolved[key] = Number(raw);
  }
  if (resolved.oneShotAuditDays < resolved.oneShotPromptDays) {
    throw new RetentionPolicyError(
      `${RETENTION_ENV.oneShotAuditDays} (${resolved.oneShotAuditDays}) must not be shorter than ${RETENTION_ENV.oneShotPromptDays} (${resolved.oneShotPromptDays})`,
    );
  }
  if (resolved.personalMetadataDays < resolved.humanMessageBodyDays) {
    throw new RetentionPolicyError(
      `${RETENTION_ENV.personalMetadataDays} (${resolved.personalMetadataDays}) must not be shorter than ${RETENTION_ENV.humanMessageBodyDays} (${resolved.humanMessageBodyDays})`,
    );
  }
  return resolved;
}

const DAY_MS = 24 * 60 * 60 * 1000;

/** `nowMs` から `days` 日前の時刻 (ms)。この時刻より古いものが期限切れ。 */
export function retentionCutoffMs(nowMs: number, days: number): number {
  return nowMs - days * DAY_MS;
}
