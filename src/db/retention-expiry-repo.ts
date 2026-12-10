/**
 * 保存期間を過ぎた本文・ID を、 表ごとに最大 `limit` 件ずつ消す SQL (spec/data/log-retention.md §2)。
 *
 * どの手順も「消した件数」を返し、 0 なら対象が尽きた。 呼び出し側 (retention-sweep) がチャンクに
 * 割って繰り返す。 期限 (cutoff) はすべて ms で受け取り、 秒で持つ表はここで秒へ直す。
 *
 * 本文は消す (空文字 / NULL) が、 行は残すのが基本 (行の時刻・種別は監査と参照に使う)。 行そのものが
 * 本文やキューで、 残す意味が無い表 (federation_outbox / discord_message_map / 消去記録) だけ行を消す。
 *
 * どの手順も 1 文で、 トランザクションを張らない (チャンクの間に他の書き込みを通す)。 DB は非同期の口越しに
 * 触る (spec/design/db-port.md)。
 *
 * SRP: 期限切れの SQL だけ。 期限の計算と繰り返しは retention-sweep。
 */

import { dialectOf } from "./port/dialect.js";
import { jsonOrEmpty, markRedacted, REDACTED_RETENTION } from "./personal-data-sql.js";
import { hasTable } from "./port/schema-introspection.js";
import type { DbParams, DbQueryable } from "./port/types.js";

const toSec = (ms: number): number => Math.floor(ms / 1000);

/** chat_messages の metadata から、 期限 (メタデータの保存期間) 後に落とす platform の ID。 */
const CHAT_ID_PATHS = ["$.discord_user_id", "$.slack_user_id", "$.discord_message_id"] as const;

export class RetentionExpiryRepo {
  constructor(private readonly db: DbQueryable) {}

  private async changed(sql: string, params: DbParams): Promise<number> {
    return (await this.db.exec(sql, params)).changes;
  }

  /**
   * chat_messages の本文。 人の発言だけでなく AI・Bot の投稿も対象にする (返信の中に人の発言を
   * 引用するため)。 本文が空でも、 まだ印の無い行は印を付ける (添付だけの発言の扱いを揃える)。
   */
  async redactChatBodies(cutoffMs: number, limit: number, nowMs: number): Promise<number> {
    const d = dialectOf(this.db);
    return this.changed(
      `UPDATE chat_messages SET text = '', metadata = ${markRedacted(d, "metadata")}
        WHERE id IN (
          SELECT id FROM chat_messages
           WHERE ts < ? AND (text <> '' OR ${d.jsonText(jsonOrEmpty(d, "metadata"), "$.redacted")} IS NULL)
           ORDER BY id LIMIT ?)`,
      [REDACTED_RETENTION, Math.floor(nowMs), toSec(cutoffMs), limit],
    );
  }

  /** chat_messages の metadata に残る platform の ID (発言者・メッセージ)。 メタデータの保存期間で落とす。 */
  async stripChatIds(cutoffMs: number, limit: number): Promise<number> {
    const d = dialectOf(this.db);
    const present = CHAT_ID_PATHS.map((path) => `${d.jsonText(jsonOrEmpty(d, "metadata"), path)} IS NOT NULL`).join(" OR ");
    return this.changed(
      `UPDATE chat_messages SET metadata = ${d.jsonRemove("metadata", CHAT_ID_PATHS)}
        WHERE id IN (
          SELECT id FROM chat_messages
           WHERE ts < ? AND ${d.jsonValid("metadata")} AND (${present})
           ORDER BY id LIMIT ?)`,
      [toSec(cutoffMs), limit],
    );
  }

  /**
   * 相談 API のセッション (provider=consult-api) の metadata に残る依頼者の生の ID (`discord_requester_user_id`・
   * `consult_api.requester`)。 メタデータの保存期間で落とす (spec/feature/org-key-budget.md §10.3)。 動いているセッションは
   * 続きの発言の判定に使うので対象にしない。 予算の人の印 (`consult_api.org_budget`) は生の ID ではないので残す。
   */
  async stripConsultApiRequesterIds(cutoffMs: number, limit: number): Promise<number> {
    const d = dialectOf(this.db);
    return this.changed(
      `UPDATE sessions SET metadata = ${d.jsonRemove("metadata", ["$.discord_requester_user_id", "$.consult_api.requester"])}
        WHERE id IN (
          SELECT id FROM sessions
           WHERE provider = 'consult-api' AND status <> 'active' AND started_at < ? AND ${d.jsonValid("metadata")}
             AND (${d.jsonText("metadata", "$.discord_requester_user_id")} IS NOT NULL
               OR ${d.jsonText("metadata", "$.consult_api.requester")} IS NOT NULL)
           LIMIT ?)`,
      [toSec(cutoffMs), limit],
    );
  }

  /** conversation_inputs の本文 (受付からの期限)。 */
  async redactConversationBodies(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `UPDATE conversation_inputs SET text = NULL
        WHERE id IN (
          SELECT id FROM conversation_inputs WHERE created_at < ? AND text IS NOT NULL ORDER BY id LIMIT ?)`,
      [Math.floor(cutoffMs), limit],
    );
  }

  /** 届け終えた conversation_inputs の本文 (配送からの短い期限)。 再送に使わないので早く消す。 */
  async redactDeliveredConversationBodies(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `UPDATE conversation_inputs SET text = NULL
        WHERE id IN (
          SELECT id FROM conversation_inputs
           WHERE state = 'delivered' AND delivered_at IS NOT NULL AND delivered_at < ? AND text IS NOT NULL
           ORDER BY id LIMIT ?)`,
      [Math.floor(cutoffMs), limit],
    );
  }

  /** conversation_inputs の発言者 (ID・表示名)。 メタデータの保存期間で落とす。 */
  async stripConversationAuthors(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `UPDATE conversation_inputs SET author_id = 'expired', author_label = NULL
        WHERE id IN (
          SELECT id FROM conversation_inputs WHERE created_at < ? AND author_id <> 'expired' ORDER BY id LIMIT ?)`,
      [Math.floor(cutoffMs), limit],
    );
  }

  /** 終わった委託の初回指示 (delegation_runs.rendered_prompt / queue_payload_json)。 人の依頼文を含む。 */
  async clearDelegationPrompts(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `UPDATE delegation_runs SET rendered_prompt = '', queue_payload_json = NULL
        WHERE id IN (
          SELECT id FROM delegation_runs
           WHERE created_at < ? AND status IN ('completed', 'failed', 'spawn_failed')
             AND (rendered_prompt <> '' OR queue_payload_json IS NOT NULL)
           LIMIT ?)`,
      [Math.floor(cutoffMs), limit],
    );
  }

  /** 子会社からの依頼の判定記録 (subsidiary_requests) の依頼文・判定の生出力・表示名。 */
  async clearSubsidiaryRequests(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `UPDATE subsidiary_requests SET instruction = '', guard_raw = '', user_label = ''
        WHERE id IN (
          SELECT id FROM subsidiary_requests
           WHERE created_at < ? AND (instruction <> '' OR guard_raw <> '' OR user_label <> '')
           LIMIT ?)`,
      [Math.floor(cutoffMs), limit],
    );
  }

  /** 閉じた個別相談の受付内容 (private_consultations.intake_json)。 */
  async clearClosedConsultationIntakes(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `UPDATE private_consultations SET intake_json = '{}'
        WHERE id IN (
          SELECT id FROM private_consultations
           WHERE status = 'closed' AND closed_at IS NOT NULL AND closed_at < ? AND intake_json <> '{}'
           LIMIT ?)`,
      [Math.floor(cutoffMs), limit],
    );
  }

  /** Slack のナレッジ検索の質問文・試行用コンテキスト・質問者 (表は初回利用時に作られる)。 */
  async clearKnowledgeSearchRequests(cutoffMs: number, limit: number): Promise<number> {
    if (!(await hasTable(this.db, "knowledge_search_requests"))) return 0;
    return this.changed(
      `UPDATE knowledge_search_requests SET query = '', trial_context = NULL, user_id = NULL
        WHERE id IN (
          SELECT id FROM knowledge_search_requests
           WHERE received_at < ? AND (query <> '' OR trial_context IS NOT NULL OR user_id IS NOT NULL)
           LIMIT ?)`,
      [toSec(cutoffMs), limit],
    );
  }

  /** 発言へのリアクション (誰が押したか)。 行ごと消す。 */
  async deleteReactions(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `DELETE FROM chat_message_reactions WHERE id IN (SELECT id FROM chat_message_reactions WHERE ts < ? LIMIT ?)`,
      [toSec(cutoffMs), limit],
    );
  }

  /** Discord のメッセージ ID と chat_messages の対応。 返信・編集の追跡にだけ使う。 行ごと消す。 */
  async deleteDiscordMessageMap(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `DELETE FROM discord_message_map WHERE discord_message_id IN (
         SELECT discord_message_id FROM discord_message_map WHERE ts < ? LIMIT ?)`,
      [toSec(cutoffMs), limit],
    );
  }

  /** 拠点へ送れずに残った連携キュー (federation_outbox)。 送信のたびの刈り込みが走らない拠点の分も消す。 */
  async deleteFederationOutbox(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `DELETE FROM federation_outbox WHERE seq IN (SELECT seq FROM federation_outbox WHERE created_at < ? LIMIT ?)`,
      [toSec(cutoffMs), limit],
    );
  }

  /** 消去の実行記録 (件数だけで本文・ID は持たない)。 メタデータの保存期間で消す。 */
  async deleteErasureLog(cutoffMs: number, limit: number): Promise<number> {
    return this.changed(
      `DELETE FROM privacy_erasure_log WHERE id IN (SELECT id FROM privacy_erasure_log WHERE created_at < ? LIMIT ?)`,
      [Math.floor(cutoffMs), limit],
    );
  }
}
