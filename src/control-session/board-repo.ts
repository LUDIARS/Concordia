/**
 * 進捗ボード (control_progress_board) の読み書き。セッションごとに最新 1 行を上書きする。
 *
 * @implements spec/feature/control-session.md §2 §4
 */
import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import { argsOf } from "../db/port/named-args.js";
import type { SessionActivityStatus } from "../control/session-classify.js";

export interface ControlBoardEntry {
  session_id: string;
  project: string;
  branch: string | null;
  /** 自動確認が記録した作業状態 (task-active 等)。記録が無ければ null。 */
  followup_state: string | null;
  /** 自動確認の作業状態の指紋。記録が無ければ null。 */
  fingerprint: string | null;
  /** 自動確認で作業状態が変わらなかった連続回数。 */
  unchanged_count: number;
  current_task: string | null;
  /** サイドチャンネル (stat-collect) の最新の現況の要約。 */
  side_summary: string | null;
  side_reported_at: number | null;
  last_activity_at: number | null;
  /** 自動確認 (stalled-session-nudge) が最後に見送った理由。 */
  last_skip_reason: string | null;
  updated_at: number;
}

export interface ControlBoardRow extends ControlBoardEntry {
  /** 管制セッションへ停止を伝えた指紋。同じ指紋は再送しない。 */
  digested_fingerprint: string | null;
  /** 観測された動きによる分類 (session-classify.ts)。未分類なら null。 */
  status: SessionActivityStatus | null;
  status_reason: string | null;
  classified_at: number | null;
  /** 最後の活動以降に巡回が届けた追加指示の数。 */
  nudge_count: number;
  nudge_last_at: number | null;
  unresponsive_reported_at: number | null;
}

export interface ControlBoardClassification {
  status: SessionActivityStatus;
  status_reason: string;
  classified_at: number;
  nudge_count: number;
  nudge_last_at: number | null;
  unresponsive_reported_at: number | null;
}

export class ControlBoardRepo {
  constructor(private readonly db: DbQueryable) {}

  /** 1 行を上書きする。停止を伝えた記録 (digested_fingerprint) と分類・追加指示の段取りは保つ。 */
  async upsert(entry: ControlBoardEntry): Promise<void> {
    await this.db.exec(`
      INSERT INTO control_progress_board (
        session_id, project, branch, followup_state, fingerprint, unchanged_count, current_task,
        side_summary, side_reported_at, last_activity_at, last_skip_reason, updated_at, digested_fingerprint
      ) VALUES (
        ?, ?, ?, ?, ?, ?, ?,
        ?, ?, ?, ?, ?, NULL
      )
      ON CONFLICT(session_id) DO UPDATE SET
        project = excluded.project, branch = excluded.branch, followup_state = excluded.followup_state,
        fingerprint = excluded.fingerprint, unchanged_count = excluded.unchanged_count,
        current_task = excluded.current_task, side_summary = excluded.side_summary,
        side_reported_at = excluded.side_reported_at, last_activity_at = excluded.last_activity_at,
        last_skip_reason = excluded.last_skip_reason, updated_at = excluded.updated_at
    `, argsOf(entry, "session_id", "project", "branch", "followup_state", "fingerprint", "unchanged_count", "current_task", "side_summary", "side_reported_at", "last_activity_at", "last_skip_reason", "updated_at"));
  }

  async list(): Promise<ControlBoardRow[]> {
    return await this.db.query<ControlBoardRow>(`SELECT * FROM control_progress_board ORDER BY project, session_id`);
  }

  async find(sessionId: string): Promise<ControlBoardRow | null> {
    return (await queryOne<ControlBoardRow>(this.db, `SELECT * FROM control_progress_board WHERE session_id = ?`, [sessionId])) ?? null;
  }

  /** 指定以外の行 (終了したセッション) を消す。 */
  async retainOnly(sessionIds: readonly string[]): Promise<number> {
    const rows = await this.db.query<{ session_id: string }>(`SELECT session_id FROM control_progress_board`);
    const keep = new Set(sessionIds);
    let removed = 0;
    for (const row of rows) {
      if (keep.has(row.session_id)) continue;
      removed += (await this.db.exec(`DELETE FROM control_progress_board WHERE session_id = ?`, [row.session_id])).changes;
    }
    return removed;
  }

  /** 分類と追加指示の段取りを保存する (巡回が毎回上書きする)。 */
  async saveClassification(sessionId: string, value: ControlBoardClassification): Promise<void> {
    await this.db.exec(`
      UPDATE control_progress_board SET status = ?, status_reason = ?,
        classified_at = ?, nudge_count = ?, nudge_last_at = ?,
        unresponsive_reported_at = ?
      WHERE session_id = ?
    `, argsOf({ ...value, session_id: sessionId }, "status", "status_reason", "classified_at", "nudge_count", "nudge_last_at", "unresponsive_reported_at", "session_id"));
  }

  async markDigested(sessionId: string, fingerprint: string): Promise<void> {
    await this.db.exec(`UPDATE control_progress_board SET digested_fingerprint = ? WHERE session_id = ?`, [fingerprint, sessionId]);
  }

  async clear(): Promise<void> {
    await this.db.exec(`DELETE FROM control_progress_board`);
  }
}
