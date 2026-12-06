/**
 * 相談の標準モデルを役職で選ぶ (spec/feature/tech-consultation.md §6、2026-10-31 neco 指示)。
 *
 * Opus 解禁により、デザイナー・サウンドは Astra、それ以外は Opus に戻す。effort は medium。
 * 相談は Cc が API を直接呼んで動かす (spec/feature/separate-account-session.md)。 CLI の閉じ込めの引数は 2026-12-06 に撤去した。
 *
 * @implements SPEC-CONSULT-PROJECTLESS
 */

import { consultRoleFolder } from "./consult-role.js";

export type ConsultModelNick = "opus" | "astra";

/** 相談の effort (自動)。 */
export const CONSULT_EFFORT = "medium";

/** 本社・子会社共通。デザイナー・サウンドは Astra、それ以外（未入力を含む）は Opus。 */
export function consultModelForRole(roleTitle: string | null | undefined): ConsultModelNick {
  const folder = consultRoleFolder(roleTitle);
  return folder === "designer" || folder === "sound" ? "astra" : "opus";
}
