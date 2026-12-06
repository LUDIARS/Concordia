/**
 * capability 判定の共通入口。
 *
 * Discord の操作面と HTTP API が別々に判定を持つと、 片方だけ権限境界を変え忘れる。
 * 判定はここへ集約する。
 *
 * `converse` 以外の操作 (起動・運用操作・終了・マージ・キルスイッチ・PowerShell・
 * リアクションワークフロー・ナレッジ取り込み) は、 その Cc の持ち主だけが行える
 * (spec/architecture/owner-authority-principles.md 原則 1)。 持ち主は役職によらず
 * すべての操作を行え、 持ち主でない人は役職が何であっても断る。 持ち主の判定器
 * (`InputAuthorityResolver`) は env だけから作られ、 未設定なら誰も持ち主にならない。
 *
 * @implements spec/feature/revisor-local-pr-submission.md — 管理者の指示に基づくセッションからのマージ
 * @implements spec/setup/owner-principal.md — 持ち主だけが操作できる
 */
import type { StaffPlatform, StaffRepo } from "../db/staff-repo.js";
import type { InputAuthorityResolver } from "./owner-principal.js";
import {
  CAPABILITY_LABEL,
  capabilityAllowed,
  type StaffCapability,
  type StaffRole,
} from "./roles.js";

export interface StaffCapabilityAuthorization {
  allowed: boolean;
  role: StaffRole | null;
  detail: string;
}

/** 持ち主でなくても行える操作。 会話は入力として受け、 扱いは入口 (ingress) が決める。 */
export function isOwnerOnlyCapability(capability: StaffCapability): boolean {
  return capability !== "converse";
}

/**
 * capability を判定する。 役職は監査の記録用に名簿を live 参照するだけで、
 * `converse` 以外の可否は持ち主かどうかで決める。
 */
export function authorizeStaffCapability(
  staff: Pick<StaffRepo, "roleOf">,
  inputAuthority: InputAuthorityResolver,
  platform: StaffPlatform,
  userId: string,
  capability: StaffCapability,
): StaffCapabilityAuthorization {
  const role = staff.roleOf(platform, userId);
  if (!isOwnerOnlyCapability(capability)) {
    return capabilityAllowed(role, capability)
      ? { allowed: true, role, detail: "authorized" }
      : { allowed: false, role, detail: `${CAPABILITY_LABEL[capability]} is not allowed` };
  }
  if (inputAuthority(platform, userId) === "owner") {
    return { allowed: true, role, detail: "authorized (owner)" };
  }
  return {
    allowed: false,
    role,
    detail: `${CAPABILITY_LABEL[capability]} is limited to the owner of this Concordia; requester is not the owner`,
  };
}
