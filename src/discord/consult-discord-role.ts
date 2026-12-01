/**
 * 相談者の guild ロールから役職を読む Discord の面 (spec/feature/tech-consultation.md §3.1)。
 * 取り出すのはロール名だけで、 判断は consultation/consult-role.ts。 読めなければ null (聞き返す)。
 * ロール名・役職はログへ出さない。
 *
 * @implements SPEC-CONSULT-ROLE-SOURCE
 */

import {
  consultRoleTitleFromRoleNames,
  findConsultRoleWord,
  type ConsultRoleMapping,
} from "../consultation/consult-role.js";
import { parseDepartmentSettings } from "../departments/settings.js";
import type { ConsultIntake } from "../dialogue/intake.js";

interface MemberRole {
  id: string;
  name: string;
  managed?: boolean;
}

interface RoleMember {
  guild: { id: string };
  roles: { cache: { values(): Iterable<MemberRole> } };
}

/** interaction.member は guild が未キャッシュだとロール id の配列になる。 その形からは読まない。 */
function isRoleMember(member: unknown): member is RoleMember {
  const candidate = member as Partial<RoleMember> | null | undefined;
  return typeof candidate?.guild?.id === "string" && typeof candidate.roles?.cache?.values === "function";
}

/** 部署の設定から対応表を読む。 部署が無い・設定が壊れているときは null (ロールから決めない)。 */
export function departmentConsultRoles(
  department: { settings_json: string } | null | undefined,
): readonly ConsultRoleMapping[] | null {
  if (!department) return null;
  try {
    return parseDepartmentSettings(department.settings_json).consult_roles;
  } catch {
    return null;
  }
}

export function consultRoleTitleOfMember(
  member: unknown,
  mappings: readonly ConsultRoleMapping[] | null,
): string | null {
  if (!mappings || !isRoleMember(member)) return null;
  // @everyone (id = guild id) と連携アプリが管理するロールは役職を表さない。
  const names = [...member.roles.cache.values()]
    .filter((role) => role.id !== member.guild.id && role.managed !== true)
    .map((role) => role.name);
  return consultRoleTitleFromRoleNames(names, mappings);
}

/**
 * モーダル送信の役職を決める。 ロールから決まればそれを使い、 無ければ入力欄の役職語だけを受け取る。
 * 入力があるのに役職語が読めなければ null (受け付けずに言い直してもらう)。
 */
export function consultModalIntake(intake: ConsultIntake, roleFromDiscord: string | null): ConsultIntake | null {
  if (roleFromDiscord) return { ...intake, role_title: roleFromDiscord };
  if (!intake.role_title) return intake;
  const typed = findConsultRoleWord(intake.role_title);
  return typed ? { ...intake, role_title: typed.title } : null;
}

/** 役職を読めなかったときの返事 (本人にだけ返す)。 入力し直せるように書いた内容を添える。 */
export function consultRoleUnreadableMessage(intake: ConsultIntake): string {
  return [
    "役職を読み取れませんでした。役職欄を「エンジニア / デザイナー / プランナー / サウンド / マネージャー / その他」のように"
      + "書いて、`/consult start` をもう一度実行してください。",
    "",
    "入力していた内容:",
    `知りたいこと: ${intake.topic}`,
    ...(intake.purpose ? [`目的: ${intake.purpose}`] : []),
  ].join("\n").slice(0, 2_000);
}
