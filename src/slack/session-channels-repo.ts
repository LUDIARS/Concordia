import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";

export interface SlackSessionChannelRow {
  session_id: string;
  channel_id: string;
  channel_name: string;
  header_ts: string | null;
  created_at: number;
  archive_due_at: number | null;
  archived_at: number | null;
}

export interface SlackSessionChannelsRepo {
  findBySessionId(sessionId: string): Promise<SlackSessionChannelRow | null>;
  findByChannelId(channelId: string): Promise<SlackSessionChannelRow | null>;
  upsert(input: {
    session_id: string;
    channel_id: string;
    channel_name: string;
    header_ts?: string | null;
    created_at?: number;
  }): Promise<void>;
  setHeaderTs(sessionId: string, headerTs: string): Promise<void>;
  scheduleArchive(sessionId: string, archiveDueAt: number): Promise<void>;
  /** 予約済み archive を取り消す (session 再開等、 archive を実行してはいけなくなったとき)。 */
  cancelArchive(sessionId: string): Promise<void>;
  listDueForArchive(now: number): Promise<SlackSessionChannelRow[]>;
  /**
   * archive 予約も archive もされていないのに、 session が終了済み・不明の channel。
   * session.ended を取りこぼした (停止中に終わった・session 行が消えた) channel を拾う。
   */
  listStaleUnscheduled(): Promise<SlackSessionChannelRow[]>;
  /**
   * 未実行の archive 予約のうち、 session が active に戻ったものを取り消す。
   * session.started を伴わない復帰 (lost → active) でも活動中の channel を archive しない。
   */
  cancelRevivedArchives(): Promise<number>;
  markArchived(sessionId: string, archivedAt: number): Promise<void>;
}

const epochSeconds = (): number => Math.floor(Date.now() / 1000);

export function makeSlackSessionChannelsRepo(
  db: DbQueryable,
  now: () => number = epochSeconds,
): SlackSessionChannelsRepo {
  return {
    async findBySessionId(sessionId) {
      return await queryOne<SlackSessionChannelRow>(db, "SELECT * FROM slack_session_channels WHERE session_id = ?", [sessionId]);
    },
    async findByChannelId(channelId) {
      return await queryOne<SlackSessionChannelRow>(db, "SELECT * FROM slack_session_channels WHERE channel_id = ?", [channelId]);
    },
    async upsert(input) {
      await db.exec(
        `INSERT INTO slack_session_channels (
           session_id, channel_id, channel_name, header_ts, created_at, archive_due_at, archived_at
         ) VALUES (?, ?, ?, ?, ?, NULL, NULL)
         ON CONFLICT(session_id) DO UPDATE SET
           channel_id = excluded.channel_id,
           channel_name = excluded.channel_name,
           header_ts = COALESCE(excluded.header_ts, slack_session_channels.header_ts)`,
        [input.session_id, input.channel_id, input.channel_name, input.header_ts ?? null, input.created_at ?? now()],
      );
    },
    async setHeaderTs(sessionId, headerTs) {
      await db.exec("UPDATE slack_session_channels SET header_ts = ? WHERE session_id = ?", [headerTs, sessionId]);
    },
    async scheduleArchive(sessionId, archiveDueAt) {
      await db.exec(
        `UPDATE slack_session_channels
            SET archive_due_at = ?, archived_at = NULL
          WHERE session_id = ?`,
        [archiveDueAt, sessionId],
      );
    },
    async cancelArchive(sessionId) {
      await db.exec(
        `UPDATE slack_session_channels
            SET archive_due_at = NULL
          WHERE session_id = ?`,
        [sessionId],
      );
    },
    async listDueForArchive(at) {
      return await db.query<SlackSessionChannelRow>(
        `SELECT * FROM slack_session_channels
          WHERE archive_due_at IS NOT NULL
            AND archive_due_at <= ?
            AND archived_at IS NULL
          ORDER BY archive_due_at ASC, created_at ASC`,
        [at],
      );
    },
    async listStaleUnscheduled() {
      return await db.query<SlackSessionChannelRow>(
        `SELECT c.* FROM slack_session_channels c
           LEFT JOIN sessions s ON s.id = c.session_id
          WHERE c.archive_due_at IS NULL
            AND c.archived_at IS NULL
            AND (s.id IS NULL OR s.status <> 'active')
          ORDER BY c.created_at ASC`,
      );
    },
    async cancelRevivedArchives() {
      const result = await db.exec(
        `UPDATE slack_session_channels
            SET archive_due_at = NULL
          WHERE archive_due_at IS NOT NULL
            AND archived_at IS NULL
            AND session_id IN (SELECT id FROM sessions WHERE status = 'active')`,
      );
      return result.changes;
    },
    async markArchived(sessionId, archivedAt) {
      await db.exec(
        `UPDATE slack_session_channels
            SET archived_at = ?, archive_due_at = NULL
          WHERE session_id = ?`,
        [archivedAt, sessionId],
      );
    },
  };
}
