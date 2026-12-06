/**
 * 相談 API (Cc が組織のキーで API を直接呼ぶ相談) で、 依頼者を受ける範囲の判定 (純関数)。
 *
 * 2026-12-06 持ち主の判断: 子会社の相談課など組織外の依頼者も、 自社サービスの利用者として組織のキーで相談を受ける
 * (API の直接呼び出し。 Commercial Terms A.1 が認める形)。 ここで決めるのは「相談 API の依頼者を受ける範囲」だけで、
 * ほかの AI 実行の認可には使わない。
 *
 * - 依頼者は、 Discord / Slack の受付が確かめて Cc の受付の控え (consult_intake_vouchers) に残した ID だけを使う。
 *   HTTP の起動要求が書いた依頼者 ID は使わない (控えが無ければ受けない)。
 * - 止めた依頼者 (管理者の一覧・env) は受けない。
 * - 子会社の相談課: その子会社の受付が確かめた依頼者なら誰でも受ける (子会社の利用者・組織外を含む)。
 *   控えの子会社と起動要求の子会社が食い違えば受けない。
 * - 本社の相談課: 持ち主・持ち主が許した相手 (owner / trusted)、 または人の手で登録・更新した名簿 (staff_members) の行がある人。
 *   名簿は発言した人を自動で作っていた (role=staff・メモ無し・updated_at = first_seen_at) ので、 自動で作られただけの行は使わない。
 *
 * @implements spec/feature/separate-account-session.md (SPEC-CC-SEPARATE-ACCOUNT-SESSION) §4
 */
import type { InputAuthority } from "../../staff/owner-principal.js";

/** 受付の控えが無い・使えないとき (403)。 */
export const CONSULT_INTAKE_UNVERIFIED = "consult_intake_unverified";
/** 本社の相談課で、 受ける範囲の外の依頼者 (403)。 */
export const CONSULT_REQUESTER_UNVERIFIED = "consult_requester_unverified";
/** 相談を止めた依頼者 (403)。 */
export const CONSULT_REQUESTER_BLOCKED = "consult_requester_blocked";

export interface RosterEntry {
  role: string;
  note: string;
  first_seen_at: number;
  updated_at: number;
}

/** 受付が確かめた依頼者 (控えの中身)。 */
export interface VerifiedIntake {
  platform: "discord" | "slack";
  requesterId: string;
  subsidiaryId: string | null;
}

/** 名簿の行が人の手で登録・更新されたものか (役職が staff 以外・メモがある・作成後に人が更新した、 のどれか)。 */
export function rosterEntryCurated(entry: RosterEntry | null): boolean {
  if (!entry) return false;
  return entry.role !== "staff" || entry.note.trim() !== "" || entry.updated_at > entry.first_seen_at;
}

export type ConsultAcceptance =
  | { ok: true; scope: "head-office" | "subsidiary" }
  | { ok: false; error: string };

export function consultAcceptance(input: {
  /** 控えから読んだ依頼者。 控えが無い・使えなければ null。 */
  intake: VerifiedIntake | null;
  /** 起動要求の子会社 (本社なら null)。 */
  requestSubsidiaryId: string | null;
  blocked: boolean;
  authority: InputAuthority | null;
  roster: RosterEntry | null;
}): ConsultAcceptance {
  const { intake } = input;
  if (!intake || !intake.requesterId.trim()) return { ok: false, error: CONSULT_INTAKE_UNVERIFIED };
  if (intake.subsidiaryId !== input.requestSubsidiaryId) return { ok: false, error: CONSULT_INTAKE_UNVERIFIED };
  if (input.blocked) return { ok: false, error: CONSULT_REQUESTER_BLOCKED };
  if (intake.subsidiaryId !== null) return { ok: true, scope: "subsidiary" };
  if (input.authority === "owner" || input.authority === "trusted") return { ok: true, scope: "head-office" };
  return rosterEntryCurated(input.roster) ? { ok: true, scope: "head-office" } : { ok: false, error: CONSULT_REQUESTER_UNVERIFIED };
}

/** env の止めた依頼者の一覧 (`discord:<id>` / `slack:<id>` / 素の ID は discord、 カンマ・空白区切り) を読む (純関数)。 */
export function parseBlockedRequesters(value: string | undefined): Set<string> {
  const keys = new Set<string>();
  for (const raw of (value ?? "").split(/[\s,]+/)) {
    const item = raw.trim();
    if (!item) continue;
    keys.add(item.includes(":") ? item : `discord:${item}`);
  }
  return keys;
}

export function requesterKey(platform: "discord" | "slack", requesterId: string): string {
  return `${platform}:${requesterId}`;
}
