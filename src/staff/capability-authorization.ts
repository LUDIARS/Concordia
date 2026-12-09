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
 * capability の可否だけを決める (名簿を読まない)。 `converse` 以外は持ち主かどうかで、 `converse` は
 * 誰でも (最低の役職が staff で、 未登録も staff 相当) 行える。 役職は可否に効かないので、 同期で決まる
 * 判定 (Discord・Slack の入口の述語) はこれを使い、 DB を待たない。
 */
export function decideStaffCapability(
  inputAuthority: InputAuthorityResolver,
  platform: StaffPlatform,
  userId: string,
  capability: StaffCapability,
): Omit<StaffCapabilityAuthorization, "role"> {
  if (!isOwnerOnlyCapability(capability)) {
    // 役職を問わない操作だけがここへ来る (CAPABILITY_MIN_ROLE が staff であることをテストで確かめる)。
    return capabilityAllowed(null, capability)
      ? { allowed: true, detail: "authorized" }
      : { allowed: false, detail: `${CAPABILITY_LABEL[capability]} is not allowed` };
  }
  if (inputAuthority(platform, userId) === "owner") {
    return { allowed: true, detail: "authorized (owner)" };
  }
  return {
    allowed: false,
    detail: `${CAPABILITY_LABEL[capability]} is limited to the owner of this Concordia; requester is not the owner`,
  };
}

/** `decideStaffCapability` の可否が許すか (同期の述語用)。 */
export function isStaffCapabilityAllowed(
  inputAuthority: InputAuthorityResolver,
  platform: StaffPlatform,
  userId: string,
  capability: StaffCapability,
): boolean {
  return decideStaffCapability(inputAuthority, platform, userId, capability).allowed;
}

/**
 * capability を判定し、 監査の記録用に役職を名簿から live 参照して添える。
 * 可否は `decideStaffCapability` と同じ (役職は可否に効かない)。
 */
export async function authorizeStaffCapability(
  staff: Pick<StaffRepo, "roleOf">,
  inputAuthority: InputAuthorityResolver,
  platform: StaffPlatform,
  userId: string,
  capability: StaffCapability,
): Promise<StaffCapabilityAuthorization> {
  const role = await staff.roleOf(platform, userId);
  return { ...decideStaffCapability(inputAuthority, platform, userId, capability), role };
}
