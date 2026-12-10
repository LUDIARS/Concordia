/**
 * プライベート相談のユースケース (application)。 部署の検査・閲覧者の決定・承認・招待・終了を持つ。
 * Discord のチャンネル操作は呼び出し側 (src/discord/consult-*) が、 ここが返した閲覧者の集合どおりに行う。
 *
 * - 対象は Bot の会社が持つ、 プライベート相談を許可した稼働中の部署だけ (tech-consultation.md §4)。
 *   子会社の部署はプロジェクトを持たない相談部署に限る (§6、 CC-CONSULT-INV-06)。
 * - 閲覧者 = 本人 + 社員名簿で部署の approver_min_role 以上の人。 呼び出し側はその guild に居る人へ
 *   絞り込めるが、 名簿の外へ広げることはできない。 以後の追加・除外は本人か権限者だけ
 *   (CC-CONSULT-INV-02)。 本人は除外できない。
 * - 本人が起動権限を持てばそのまま open、 持たなければ承認待ち。 承認できるのは起動権限を持つ閲覧者。
 *
 * @implements SPEC-CONSULT-PRIVATE
 * @implements SPEC-CONSULT-MEMBERS
 * @implements SPEC-CONSULT-CLOSE
 */

import type { DepartmentRow } from "../db/departments-repo.js";
import type {
  PrivateConsultationMemberReason,
  PrivateConsultationMemberRow,
  PrivateConsultationRow,
  PrivateConsultationsRepo,
} from "../db/private-consultations-repo.js";
import { parseDepartmentSettings, type DepartmentPrivateConsultation } from "../departments/settings.js";
import { isConsultIntakeComplete, normalizeConsultIntake, type ConsultIntake } from "../dialogue/intake.js";
import type { Awaitable } from "../shared/awaitable.js";

export type PrivateConsultationStore = Pick<PrivateConsultationsRepo,
  "create" | "find" | "findByChannel" | "findBySession" | "setChannel" | "markOpen" | "setSession" | "markClosed"
  | "reopen" | "markChannelDeleted" | "addMember" | "removeMember" | "members">;

export interface PrivateConsultationPorts {
  store: PrivateConsultationStore;
  department(id: string): Awaitable<DepartmentRow | null>;
  /** 社員名簿で role 以上の Discord ユーザー。 */
  approvers(minRole: DepartmentPrivateConsultation["approver_min_role"]): Awaitable<readonly string[]>;
  /** 起動権限 (社員名簿の session_spawn)。 */
  canLaunch(userId: string): boolean;
  /** プロジェクトを持たない相談部署か (projectless-consult.ts)。 子会社の部署はこれが真のときだけ受ける。 */
  isProjectless(department: DepartmentRow): Awaitable<boolean>;
  now?: () => number;
}

export type PrivateConsultationError =
  | "department_not_found"
  | "department_archived"
  | "department_not_private"
  | "department_other_organization"
  | "subsidiary_requires_projectless"
  | "department_settings_invalid"
  | "intake_incomplete"
  | "consultation_not_found"
  | "consultation_closed"
  | "not_pending_approval"
  | "not_allowed"
  | "cannot_remove_requester"
  | "requester_only"
  | "requester_or_approver_only"
  | "consultation_open"
  | "channel_deleted";

export type Result<T> = { ok: true } & T | { ok: false; error: PrivateConsultationError };

export interface StartedConsultation {
  consultation: PrivateConsultationRow;
  members: PrivateConsultationMemberRow[];
  /** 本人に起動権限が無く、 権限者の承認を待つ。 */
  needsApproval: boolean;
  /** 相談先の部署名 (チャンネルへ相談内容を投稿し直すときの見出し)。 */
  departmentName: string;
}

export class PrivateConsultationService {
  private readonly now: () => number;

  constructor(private readonly ports: PrivateConsultationPorts) {
    this.now = ports.now ?? Date.now;
  }

  /** `/consult start` の受付。 チャンネルを作る前に部署と閲覧者を確定する。 */
  async start(input: {
    departmentId: string;
    /** この Bot (論理 runtime) の会社。 本社なら null。 */
    runtimeSubsidiaryId: string | null;
    requesterUserId: string;
    intake: Partial<Record<keyof ConsultIntake, unknown>>;
    /**
     * 閲覧者に入れてよい人 (例: その guild に居る人)。 指定すれば権限者をこの集合で絞る。
     * 名簿の権限者に無い人はここに挙げても足されない。
     */
    viewerCandidates?: readonly string[];
  }): Promise<Result<StartedConsultation>> {
    const checked = await this.privateDepartment(input.departmentId, input.runtimeSubsidiaryId);
    if (!checked.ok) return checked;
    const intake = normalizeConsultIntake(input.intake);
    if (!isConsultIntakeComplete(intake)) return { ok: false, error: "intake_incomplete" };
    // 名簿は書き込みの前に読む (以下の書き込みは await を挟まない)。
    const approvers = await this.ports.approvers(checked.settings.approver_min_role);
    const now = this.now();
    const launchable = this.ports.canLaunch(input.requesterUserId);
    // いったん承認待ちで作り、 本人が起動権限を持てば本人の承認として開く (承認者と時刻を必ず残す)。
    const consultation = await this.ports.store.create({
      subsidiary_id: checked.department.subsidiary_id,
      department_id: checked.department.id,
      requester_user_id: input.requesterUserId,
      status: "pending_approval",
      intake_json: JSON.stringify(intake),
    }, now);
    if (launchable) await this.ports.store.markOpen(consultation.id, input.requesterUserId, now);
    await this.addMember(consultation.id, input.requesterUserId, "requester", input.requesterUserId, now);
    const candidates = input.viewerCandidates ? new Set(input.viewerCandidates) : null;
    for (const approver of approvers) {
      if (approver === input.requesterUserId || (candidates && !candidates.has(approver))) continue;
      await this.addMember(consultation.id, approver, "approver", "system", now);
    }
    return {
      ok: true,
      consultation: (await this.ports.store.find(consultation.id))!,
      members: await this.ports.store.members(consultation.id),
      needsApproval: !launchable,
      departmentName: checked.department.name,
    };
  }

  /** 承認待ちの相談を、 起動権限を持つ閲覧者が承認する。 */
  async approve(consultationId: string, approverUserId: string): Promise<Result<{ consultation: PrivateConsultationRow }>> {
    const consultation = await this.ports.store.find(consultationId);
    if (!consultation) return { ok: false, error: "consultation_not_found" };
    if (consultation.status !== "pending_approval") return { ok: false, error: "not_pending_approval" };
    const isMember = (await this.ports.store.members(consultationId)).some((m) => m.platform_user_id === approverUserId);
    if (!isMember || !this.ports.canLaunch(approverUserId)) return { ok: false, error: "not_allowed" };
    if (!await this.ports.store.markOpen(consultationId, approverUserId, this.now())) {
      return { ok: false, error: "not_pending_approval" };
    }
    return { ok: true, consultation: (await this.ports.store.find(consultationId))! };
  }

  async invite(consultationId: string, actorUserId: string, targetUserId: string): Promise<Result<{ member: PrivateConsultationMemberRow }>> {
    const allowed = await this.memberAction(consultationId, actorUserId);
    if (!allowed.ok) return allowed;
    await this.addMember(consultationId, targetUserId, "invited", actorUserId, this.now());
    const member = (await this.ports.store.members(consultationId)).find((m) => m.platform_user_id === targetUserId)!;
    return { ok: true, member };
  }

  async remove(consultationId: string, actorUserId: string, targetUserId: string): Promise<Result<{ removed: boolean }>> {
    const allowed = await this.memberAction(consultationId, actorUserId);
    if (!allowed.ok) return allowed;
    if (targetUserId === allowed.consultation.requester_user_id) return { ok: false, error: "cannot_remove_requester" };
    return { ok: true, removed: await this.ports.store.removeMember(consultationId, targetUserId, this.now()) };
  }

  /** セッションの終了・消失、 またはチャンネルの喪失で閉じる (冪等)。 */
  async close(consultationId: string): Promise<boolean> {
    return await this.ports.store.markClosed(consultationId, this.now());
  }

  /**
   * 閉じた相談を相談者本人が再開する (2026-10-06 neco 指示「技術相談についてはセッション再開可能にする」)。
   * 開き直した相談を返す。 セッションの起動は呼び出し側 (consult-flow) が同じチャンネルへ行う。
   */
  async reopen(consultationId: string, actorUserId: string): Promise<Result<{ consultation: PrivateConsultationRow }>> {
    const owned = await this.requesterAction(consultationId, actorUserId);
    if (!owned.ok) return owned;
    if (owned.consultation.status !== "closed") return { ok: false, error: "consultation_open" };
    const department = await this.ports.department(owned.consultation.department_id);
    if (!department) return { ok: false, error: "department_not_found" };
    if (department.archived_at !== null) return { ok: false, error: "department_archived" };
    if (!await this.ports.store.reopen(consultationId, this.now())) return { ok: false, error: "channel_deleted" };
    return { ok: true, consultation: (await this.ports.store.find(consultationId))! };
  }

  /**
   * チャンネルを消す前の確認と記録。 相談者本人 (2026-10-06 neco 指示「消したいときは本人が消す」) と、
   * その相談の権限者 (管理者、 同日「管理者は押せるようにしといて」) が消せる。 招待された人は消せない。
   * セッションが動いている間は消させない。 チャンネル自体の削除は呼び出し側が行う。
   */
  async markChannelDeletedByOwner(consultationId: string, actorUserId: string): Promise<Result<{ channelId: string }>> {
    const owned = await this.requesterAction(consultationId, actorUserId, { allowApprover: true });
    if (!owned.ok) return owned;
    if (owned.consultation.status === "open") return { ok: false, error: "consultation_open" };
    const channelId = owned.consultation.channel_id;
    if (!channelId) return { ok: false, error: "channel_deleted" };
    await this.ports.store.markChannelDeleted(consultationId, this.now());
    return { ok: true, channelId };
  }

  /** 現在の閲覧者としての行 (除外済みなら null)。 */
  async memberOf(consultationId: string, userId: string): Promise<PrivateConsultationMemberRow | null> {
    return (await this.ports.store.members(consultationId)).find((member) => member.platform_user_id === userId) ?? null;
  }

  /** 承認前に預かったヒアリング。 */
  intakeOf(consultation: PrivateConsultationRow): ConsultIntake {
    try {
      return normalizeConsultIntake(JSON.parse(consultation.intake_json) as Record<string, unknown>);
    } catch {
      // 自分で書いた JSON なので壊れていることは想定しないが、 起動を止めずに空の前提で扱う。
      return normalizeConsultIntake({});
    }
  }

  private async privateDepartment(departmentId: string, runtimeSubsidiaryId: string | null): Promise<
    | { ok: true; department: DepartmentRow; settings: DepartmentPrivateConsultation }
    | { ok: false; error: PrivateConsultationError }> {
    const department = await this.ports.department(departmentId);
    if (!department) return { ok: false, error: "department_not_found" };
    // 部署は Bot の会社のものだけ (他社の部署の相談チャンネルを作らない)。
    if (department.subsidiary_id !== runtimeSubsidiaryId) return { ok: false, error: "department_other_organization" };
    if (department.archived_at !== null) return { ok: false, error: "department_archived" };
    // 子会社のセッションは関係プロジェクトで起動範囲を閉じる。 例外はプロジェクトを持たない相談部署だけで、
    // その起動は空の相談用ディレクトリとツール制限で閉じ込める (tech-consultation.md §6)。
    if (department.subsidiary_id !== null && !(await this.ports.isProjectless(department))) {
      return { ok: false, error: "subsidiary_requires_projectless" };
    }
    let settings: DepartmentPrivateConsultation;
    try {
      settings = parseDepartmentSettings(department.settings_json).private;
    } catch {
      return { ok: false, error: "department_settings_invalid" };
    }
    if (!settings.enabled) return { ok: false, error: "department_not_private" };
    return { ok: true, department, settings };
  }

  private async requesterAction(consultationId: string, actorUserId: string, options: { allowApprover?: boolean } = {}):
    Promise<| { ok: true; consultation: PrivateConsultationRow }
    | { ok: false; error: PrivateConsultationError }> {
    const consultation = await this.ports.store.find(consultationId);
    if (!consultation) return { ok: false, error: "consultation_not_found" };
    const isApprover = options.allowApprover === true && (await this.ports.store.members(consultationId))
      .some((member) => member.platform_user_id === actorUserId && member.reason === "approver" && member.removed_at === null);
    if (consultation.requester_user_id !== actorUserId && !isApprover) {
      return { ok: false, error: options.allowApprover ? "requester_or_approver_only" : "requester_only" };
    }
    if (consultation.channel_deleted_at !== null) return { ok: false, error: "channel_deleted" };
    return { ok: true, consultation };
  }

  private async memberAction(consultationId: string, actorUserId: string):
    Promise<| { ok: true; consultation: PrivateConsultationRow }
    | { ok: false; error: PrivateConsultationError }> {
    const consultation = await this.ports.store.find(consultationId);
    if (!consultation) return { ok: false, error: "consultation_not_found" };
    if (consultation.status === "closed") return { ok: false, error: "consultation_closed" };
    const actor = (await this.ports.store.members(consultationId)).find((m) => m.platform_user_id === actorUserId);
    if (!actor || (actor.reason !== "requester" && actor.reason !== "approver")) return { ok: false, error: "not_allowed" };
    return { ok: true, consultation };
  }

  private async addMember(
    consultationId: string,
    userId: string,
    reason: PrivateConsultationMemberReason,
    addedBy: string,
    now: number,
  ): Promise<void> {
    await this.ports.store.addMember({ consultation_id: consultationId, platform_user_id: userId, reason, added_by: addedBy }, now);
  }
}
