import { dialectOf } from "./port/dialect.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable, DbValue } from "./port/types.js";

/**
 * チャット channel:
 *  - chitchat:     雑談
 *  - consultation: 仕事の相談
 *  - 報告:         セッション終了時のレポート独白 (他 AI からの reply 期待)
 *  - ぼやき:       独り言 / つぶやき。低確率で AI が反応する
 *  - system:       Concordia 自身の通知 (replies 不要)
 *  - genius:       Genius (判断カード DB) の補完質問。作業の相談 (consultation) と
 *                  混ざると「答えるまで進めない」ように見えるので面を分ける。
 *                  未回答はセッション終了時にここへ回収する。
 */
export type ChatChannel = "chitchat" | "consultation" | "報告" | "ぼやき" | "system" | "genius";

export interface ChatMessageRow {
  id: number;
  channel: ChatChannel;
  session_id: string | null;
  author_label: string;
  ts: number;
  text: string;
  in_reply_to: number | null;
  is_actionable: number;
  metadata: string | null;
}

export interface ChatMessageInsert {
  channel: ChatChannel;
  session_id: string | null;
  author_label: string;
  text: string;
  in_reply_to: number | null;
  is_actionable: boolean;
  metadata?: string | null;
}

/**
 * chat_messages の読み書き (非同期の DB の口、spec/design/db-port.md)。 口 (DbPort) でも、呼ぶ側の
 * トランザクションの口 (DbTransaction) でも作れる。 巡回の投稿は run の確定と同じトランザクションで
 * `new ChatRepo(tx).insert(...)` を呼ぶ (rule-runs-repo.ts の commitChat)。
 */
export class ChatRepo {
  constructor(private readonly db: DbQueryable) {}

  async insert(input: ChatMessageInsert, nowSec = Math.floor(Date.now() / 1000)): Promise<ChatMessageRow> {
    const row = await queryOne<ChatMessageRow>(
      this.db,
      `INSERT INTO chat_messages(channel, session_id, author_label, ts, text, in_reply_to, is_actionable, metadata)
       VALUES (?, ?, ?, ?, ?, ?, ?, ?)
       RETURNING *`,
      [
        input.channel,
        input.session_id,
        input.author_label,
        nowSec,
        input.text,
        input.in_reply_to,
        input.is_actionable ? 1 : 0,
        input.metadata ?? null,
      ],
    );
    if (!row) throw new Error("chat message insert returned no row");
    return row;
  }

  findById(id: number): Promise<ChatMessageRow | null> {
    return queryOne<ChatMessageRow>(this.db, `SELECT * FROM chat_messages WHERE id = ?`, [id]);
  }

  /**
   * 指定セッションが書いた直近のメッセージ 1 件。 standalone 絵文字 (🙏 等) を
   * 「直前のメッセージへのリアクション」として扱うときの対象解決に使う。
   */
  latestForSession(sessionId: string): Promise<ChatMessageRow | null> {
    return queryOne<ChatMessageRow>(
      this.db,
      `SELECT * FROM chat_messages WHERE session_id = ? ORDER BY ts DESC, id DESC LIMIT 1`,
      [sessionId],
    );
  }

  /**
   * 同じ宛先で afterId より後の人間の発言数。 Discord ingress (bot 除外済み) か明示の human origin だけを数え、
   * 巡回・bot・system の自動発言は数えない (spec/feature/patrol-chat.md §7)。 externalChannelId は巡回の
   * 個別チャンネル (Discord channel ID): 指定すればそのチャンネルの発言だけ、 null なら個別チャンネルの発言を
   * 除いた本社の発言だけを数える。
   */
  async countHumanAfter(channel: string, afterId: number, externalChannelId: string | null = null): Promise<number> {
    const d = dialectOf(this.db);
    const row = await queryOne<{ n: number }>(
      this.db,
      `SELECT COUNT(*) AS n FROM chat_messages
       WHERE channel = ? AND id > ?
         AND ${d.jsonValid("metadata")}
         AND (
           (${d.jsonText("metadata", "$.source")} = 'discord' AND COALESCE(${d.jsonText("metadata", "$.discord_user_id")}, '') <> '')
           OR ${d.jsonText("metadata", "$.origin")} = 'human'
         )
         AND COALESCE(${d.jsonText("metadata", "$.patrol_discord_channel_id")}, '') = ?`,
      [channel, afterId, externalChannelId ?? ""],
    );
    return Number(row?.n ?? 0);
  }

  list(filter: {
    channel?: ChatChannel;
    sessionId?: string;
    attachmentsOnly?: boolean;
    since?: number;
    limit?: number;
  }): Promise<ChatMessageRow[]> {
    const where: string[] = [];
    const args: DbValue[] = [];
    if (filter.sessionId) { where.push("session_id = ?"); args.push(filter.sessionId); }
    // metadata は JSON テキスト。 LIKE の '%' / '_' を含む値は無いキー名なので
    // エスケープ不要だが、 key 名そのものを探して添付なしの行を絞り込む。
    if (filter.attachmentsOnly) where.push("metadata LIKE '%\"attachment_paths\"%'");
    if (filter.channel) { where.push("channel = ?"); args.push(filter.channel); }
    if (filter.since !== undefined) { where.push("ts >= ?"); args.push(filter.since); }
    const sql =
      `SELECT * FROM chat_messages ` +
      `${where.length ? "WHERE " + where.join(" AND ") : ""} ` +
      `ORDER BY ts DESC, id DESC LIMIT ?`;
    args.push(filter.limit ?? 50);
    return this.db.query<ChatMessageRow>(sql, args);
  }
}
