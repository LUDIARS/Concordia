/**
 * プライベート相談 (private_consultations / private_consultation_members) の repository。
 * 保存と照会だけを持つ。 状態遷移と権限の判定は src/consultation/ の service が持つ。
 *
 * ヒアリング (intake_json) は承認前の起動待ちにだけ使い、 ログへ出さない (CC-CONSULT-INV-05)。
 *
 * @implements SPEC-CONSULT-PRIVATE
 * @implements SPEC-CONSULT-MEMBERS
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";

export type PrivateConsultationStatus = "pending_approval" | "open" | "closed";
export type PrivateConsultationMemberReason = "requester" | "approver" | "invited";
/** 後始末の状態 (tech-consultation.md §7)。 legacy は導入前の相談で、 自動の判定・削除をしない。 */
export type PrivateConsultationWrapStatus = "pending" | "asking" | "done" | "legacy";

export interface PrivateConsultationRow {
  id: string;
  subsidiary_id: string | null;
  department_id: string;
  requester_user_id: string;
  channel_id: string | null;
  session_id: string | null;
  status: PrivateConsultationStatus;
  intake_json: string;
  approved_by: string | null;
  approved_at: number | null;
  closed_at: number | null;
  wrap_status: PrivateConsultationWrapStatus;
  share_asked_at: number | null;
  channel_deleted_at: number | null;
  created_at: number;
  updated_at: number;
}

export interface PrivateConsultationMemberRow {
  consultation_id: string;
  platform_user_id: string;
  reason: PrivateConsultationMemberReason;
  added_by: string;
  added_at: number;
  removed_at: number | null;
}

export interface PrivateConsultationCreateInput {
  subsidiary_id: string | null;
  department_id: string;
  requester_user_id: string;
  status: Exclude<PrivateConsultationStatus, "closed">;
  intake_json: string;
}

export class PrivateConsultationsRepo {
  constructor(private readonly db: DbQueryable) {}

  async create(input: PrivateConsultationCreateInput, now: number = Date.now()): Promise<PrivateConsultationRow> {
    const id = `pc_${randomUUID().replace(/-/g, "")}`;
    await this.db.exec(`
      INSERT INTO private_consultations(id, subsidiary_id, department_id, requester_user_id, channel_id, session_id,
        status, intake_json, approved_by, approved_at, closed_at, created_at, updated_at)
      VALUES (?, ?, ?, ?, NULL, NULL, ?, ?, NULL, NULL, NULL, ?, ?)
    `, [id, input.subsidiary_id, input.department_id, input.requester_user_id, input.status, input.intake_json, now, now]);
    return (await this.find(id))!;
  }

  async find(id: string): Promise<PrivateConsultationRow | null> {
    return (await queryOne<PrivateConsultationRow>(this.db, "SELECT * FROM private_consultations WHERE id = ?", [id]))
      ?? null;
  }

  async findByChannel(channelId: string): Promise<PrivateConsultationRow | null> {
    return (await queryOne<PrivateConsultationRow>(this.db, "SELECT * FROM private_consultations WHERE channel_id = ?", [channelId])) ?? null;
  }

  async findBySession(sessionId: string): Promise<PrivateConsultationRow | null> {
    return (await queryOne<PrivateConsultationRow>(this.db, "SELECT * FROM private_consultations WHERE session_id = ? ORDER BY created_at DESC LIMIT 1", [sessionId])) ?? null;
  }

  async setChannel(id: string, channelId: string, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_consultations SET channel_id = ?, updated_at = ? WHERE id = ?", [channelId, now, id]);
  }

  /** 承認 (または起動権限を持つ本人の開始) で open にする。 既に open / closed なら変えない。 */
  async markOpen(id: string, approvedBy: string, now: number = Date.now()): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE private_consultations SET status = 'open', approved_by = ?, approved_at = ?, updated_at = ?
      WHERE id = ? AND status = 'pending_approval'
    `, [approvedBy, now, now, id])).changes > 0;
  }

  async setSession(id: string, sessionId: string, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_consultations SET session_id = ?, updated_at = ? WHERE id = ?", [sessionId, now, id]);
  }

  /** 閉じる (冪等)。 実際に閉じたときだけ true。 */
  async markClosed(id: string, now: number = Date.now()): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE private_consultations SET status = 'closed', closed_at = ?, updated_at = ?
      WHERE id = ? AND status != 'closed'
    `, [now, now, id])).changes > 0;
  }

  /**
   * 閉じた相談を開き直す (技術相談の再開、 tech-consultation.md §7)。 チャンネルが残っているときだけ。
   * 24 時間の期限は再開した時刻から数え直し、 後始末 (共有の判定) も次に閉じたときにやり直す。
   */
  async reopen(id: string, now: number = Date.now()): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE private_consultations
      SET status = 'open', approved_at = ?, closed_at = NULL, wrap_status = 'pending', share_asked_at = NULL, updated_at = ?
      WHERE id = ? AND status = 'closed' AND channel_id IS NOT NULL AND channel_deleted_at IS NULL
    `, [now, now, id])).changes > 0;
  }

  /** 開いている相談 (24 時間の期限を見る)。 */
  async listOpen(): Promise<PrivateConsultationRow[]> {
    return await this.db.query<PrivateConsultationRow>("SELECT * FROM private_consultations WHERE status = 'open' ORDER BY created_at");
  }

  /** 閉じたが後始末をまだしていない相談。 */
  async listClosedPendingWrap(): Promise<PrivateConsultationRow[]> {
    return await this.db.query<PrivateConsultationRow>("SELECT * FROM private_consultations WHERE status = 'closed' AND wrap_status = 'pending' ORDER BY closed_at");
  }

  /** 共有を問うている相談。 */
  async listAsking(): Promise<PrivateConsultationRow[]> {
    return await this.db.query<PrivateConsultationRow>("SELECT * FROM private_consultations WHERE wrap_status = 'asking' ORDER BY share_asked_at");
  }

  /** 後始末が済んだのにチャンネルが残っている相談 (削除の再試行)。 */
  async listDoneWithChannel(): Promise<PrivateConsultationRow[]> {
    return await this.db.query<PrivateConsultationRow>(`
      SELECT * FROM private_consultations
      WHERE wrap_status = 'done' AND channel_id IS NOT NULL AND channel_deleted_at IS NULL
      ORDER BY updated_at
    `);
  }

  /** 後始末を 1 段進める。 期待する現在の状態のときだけ変える (二重処理を防ぐ)。 */
  async advanceWrap(
    id: string,
    from: PrivateConsultationWrapStatus,
    to: Exclude<PrivateConsultationWrapStatus, "legacy">,
    now: number = Date.now(),
  ): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE private_consultations
      SET wrap_status = ?, share_asked_at = CASE WHEN ? = 'asking' THEN ? ELSE share_asked_at END, updated_at = ?
      WHERE id = ? AND wrap_status = ?
    `, [to, to, now, now, id, from])).changes > 0;
  }

  /** 削除済みのチャンネルを作り直したとき、 新しいチャンネルへ付け替えて削除の記録を外す。 */
  async restoreChannel(id: string, channelId: string, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_consultations SET channel_id = ?, channel_deleted_at = NULL, updated_at = ? WHERE id = ?", [channelId, now, id]);
  }

  async markChannelDeleted(id: string, now: number = Date.now()): Promise<void> {
    await this.db.exec("UPDATE private_consultations SET channel_deleted_at = ?, updated_at = ? WHERE id = ? AND channel_deleted_at IS NULL", [now, now, id]);
  }

  /** 閲覧者を加える。 除外済みの人を加え直したら理由と時刻を更新する。 */
  async addMember(input: Omit<PrivateConsultationMemberRow, "added_at" | "removed_at">, now: number = Date.now()): Promise<void> {
    await this.db.exec(`
      INSERT INTO private_consultation_members(consultation_id, platform_user_id, reason, added_by, added_at, removed_at)
      VALUES (?, ?, ?, ?, ?, NULL)
      ON CONFLICT(consultation_id, platform_user_id) DO UPDATE SET
        reason = CASE WHEN private_consultation_members.removed_at IS NULL
          THEN private_consultation_members.reason ELSE excluded.reason END,
        added_by = CASE WHEN private_consultation_members.removed_at IS NULL
          THEN private_consultation_members.added_by ELSE excluded.added_by END,
        added_at = CASE WHEN private_consultation_members.removed_at IS NULL
          THEN private_consultation_members.added_at ELSE excluded.added_at END,
        removed_at = NULL
    `, [input.consultation_id, input.platform_user_id, input.reason, input.added_by, now]);
  }

  async removeMember(consultationId: string, userId: string, now: number = Date.now()): Promise<boolean> {
    return (await this.db.exec(`
      UPDATE private_consultation_members SET removed_at = ?
      WHERE consultation_id = ? AND platform_user_id = ? AND removed_at IS NULL
    `, [now, consultationId, userId])).changes > 0;
  }

  /** 現在の閲覧者 (除外済みを除く)。 */
  async members(consultationId: string): Promise<PrivateConsultationMemberRow[]> {
    return await this.db.query<PrivateConsultationMemberRow>(`
      SELECT * FROM private_consultation_members WHERE consultation_id = ? AND removed_at IS NULL
      ORDER BY added_at, platform_user_id
    `, [consultationId]);
  }
}
