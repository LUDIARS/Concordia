/**
 * session_stats DB access layer.
 *
 * - active session が 10 分毎に POST する現況スナップショット (JSON) を蓄積
 * - 他 session (フラットなエージェントチーム) からも GET 可能
 * - latest 取得 / 履歴取得 / 全 session の最新を一括取得
 */

import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";

export interface SessionStatRow {
  id: number;
  session_id: string;
  ts: number;
  payload: string; // JSON 文字列
}

export interface LatestStatPerSession {
  session_id: string;
  latest_ts: number;
  payload: string;
}

export class StatsRepo {
  constructor(private readonly db: DbQueryable) {}

  /** stat を 1 件追加. payload は object でも文字列でもよい. */
  async insert(input: { session_id: string; ts?: number; payload: object | string }): Promise<SessionStatRow> {
    const ts = input.ts ?? Math.floor(Date.now() / 1000);
    const payloadStr = typeof input.payload === "string" ? input.payload : JSON.stringify(input.payload);
    return (await queryOne<SessionStatRow>(this.db, `INSERT INTO session_stats(session_id, ts, payload) VALUES (?, ?, ?) RETURNING *`, [input.session_id, ts, payloadStr]))!;
  }

  async findById(id: number): Promise<SessionStatRow | null> {
    return (
      (await queryOne<SessionStatRow>(this.db, `SELECT * FROM session_stats WHERE id = ?`, [id])) ??
      null
    );
  }

  /** 指定 session の最新 1 件. */
  async latest(sessionId: string): Promise<SessionStatRow | null> {
    return (
      (await queryOne<SessionStatRow>(this.db, `SELECT * FROM session_stats WHERE session_id = ? ORDER BY ts DESC LIMIT 1`, [sessionId])) ?? null
    );
  }

  /** 指定 session の履歴 (新しい順). */
  async history(sessionId: string, limit = 50): Promise<SessionStatRow[]> {
    return await this.db.query<SessionStatRow>(`SELECT * FROM session_stats WHERE session_id = ? ORDER BY ts DESC LIMIT ?`, [sessionId, limit]);
  }

  /**
   * 全 session の最新 stat を 1 件ずつ返す (フラットチーム閲覧用).
   * Concordia の他 session が「今みんな何やってる?」 を取るときの入口.
   */
  async latestPerSession(): Promise<LatestStatPerSession[]> {
    return await this.db.query<LatestStatPerSession>(`SELECT s.session_id, s.ts AS latest_ts, s.payload
         FROM session_stats s
         JOIN (
           SELECT session_id, MAX(ts) AS max_ts
           FROM session_stats
           GROUP BY session_id
         ) m ON m.session_id = s.session_id AND m.max_ts = s.ts
         ORDER BY s.ts DESC`);
  }

  /**
   * 指定 session の「最後に stat が記録された ts」 を返す (秒、 無ければ null).
   * スケジューラの 10 分間隔判定用.
   */
  async lastTs(sessionId: string): Promise<number | null> {
    const row = await queryOne<{ ts: number | null }>(this.db, `SELECT MAX(ts) AS ts FROM session_stats WHERE session_id = ?`, [sessionId]);
    return row?.ts ?? null;
  }

  /** ts より古い stat を全削除し、削除件数を返す。 */
  async purgeOlderThan(cutoffTs: number): Promise<number> {
    const r = await this.db.exec(`DELETE FROM session_stats WHERE ts < ?`, [cutoffTs]);
    return Number(r.changes ?? 0);
  }
}
