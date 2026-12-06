/**
 * 会話の保留の判定 (純関数のみ)。
 *
 * セッションのチャンネルへ書かれた発言を、 AI へそのまま渡すか、 保留して持ち主が採るのを待つかを決める。
 * 発言者の判定 (owner / trusted / other) は owner-principal.ts の判定器が、 セッションが個人契約か
 * 別アカウントかはセッションの metadata の印が決める。 ここはその 2 つから結論を出すだけにする。
 *
 *   owner   … 渡す。
 *   trusted … 別アカウント (組織の API キー) で動くセッションなら渡す。 個人契約なら保留する (決定 D8)。
 *   other   … 保留する。
 *
 * 例外: 相談 API のセッション (Cc が組織の API キーで動かす相談) では、 Cc 自身が起動のときに登録した依頼者
 * (受付の控えで確かめた人。 metadata の `consult_api.requester`。 PATCH では書き換えられない) の発言は渡す。
 * 相談 API では依頼者の続きの発言が相談そのものなので、 持ち主の採用を待たない (決定 D8 の個人契約の保留とは別の、
 * 組織のキーの経路。 spec/feature/separate-account-session.md §6)。
 *
 * セッションの印が無い・読めないときは個人契約として扱う (安全側)。
 *
 * @implements spec/feature/conversation-hold.md
 * @implements spec/plan/2026-12-05-distributed-execution-design.md 第 4.1 章・第 3 部「会話の保留と採用」・決定 D8
 */

import type { InputAuthority, InputAuthorityResolver, OwnerPlatform } from "../staff/owner-principal.js";
import { readConsultApiMetadata } from "../consultation/api/consult-api-session.js";

/** セッションがどの契約で動くか。 personal = 持ち主の個人契約、 separate = 別アカウント (組織の API キー)。 */
export type SessionAccount = "personal" | "separate";

/** セッションの metadata でこの印を持つキー。 */
export const SESSION_ACCOUNT_METADATA_KEY = "account";

export type ConversationInputDecision = "deliver" | "hold";

/** 保留した発言者へ返す文言。 他者の発言が持ち主の AI 事業者へ送られ得ることもここで告知する (第 4.4 章)。 */
export const HELD_INPUT_REPLY =
  "保留しました。持ち主が採用すると渡ります。(採用された発言は、持ち主が使う AI 事業者へ送られます)";

/** 採用・破棄の対象が見つからない (期限切れ・採用済み) ときの返事。 */
export const HELD_INPUT_MISSING_REPLY = "保留中の発言が見つかりません。期限が切れたか、すでに採用・破棄されています。";

export const HELD_INPUT_DISCARDED_REPLY = "保留中の発言を破棄しました。";

/** 保留の置き場所が配線されていない経路の返事。 渡さないことだけを伝える (採用はできない)。 */
export const HELD_INPUT_UNAVAILABLE_REPLY = "この Cc の持ち主以外の発言は、このセッションへ渡しません。";

/** 持ち主だけの操作を、 持ち主でない人が試みたときの返事 (end-session の発話と揃える)。 */
export const OWNER_ONLY_OPERATION_REPLY = "この操作はこの Cc の持ち主だけが行えます。";

/** セッションの metadata (JSON 文字列) から契約の印を読む。 無い・読めない・知らない値は personal。 */
export function readSessionAccount(metadata: string | null | undefined): SessionAccount {
  if (!metadata) return "personal";
  try {
    const value = (JSON.parse(metadata) as Record<string, unknown>)[SESSION_ACCOUNT_METADATA_KEY];
    return value === "separate" ? "separate" : "personal";
  } catch {
    return "personal";
  }
}

/** 発言者が、 相談 API のセッションに Cc が登録した依頼者か (metadata の consult_api.requester と一致するか)。 */
export function isRegisteredConsultRequester(metadata: string | null | undefined, platform: OwnerPlatform, userId: string): boolean {
  const requester = readConsultApiMetadata(metadata)?.requester;
  return !!requester && requester.platform === platform && requester.id === userId;
}

/** 判定器を引く。 未注入なら other (fail-closed)。 */
export function inputAuthorityOf(
  resolver: InputAuthorityResolver | undefined,
  platform: OwnerPlatform,
  userId: string,
): InputAuthority {
  return resolver?.(platform, userId) ?? "other";
}

/** 発言を渡すか保留するか。 */
export function decideConversationInput(input: {
  authority: InputAuthority;
  account: SessionAccount;
  /** 相談 API のセッションに Cc が登録した依頼者の発言か。 */
  registeredConsultRequester?: boolean;
}): ConversationInputDecision {
  if (input.authority === "owner") return "deliver";
  if (input.registeredConsultRequester === true) return "deliver";
  if (input.authority === "trusted" && input.account === "separate") return "deliver";
  return "hold";
}

export type HoldCommand = "adopt" | "discard";

/**
 * 持ち主の返信が「採用」「破棄」か。 前後の空白と末尾の句読点・感嘆符だけを許し、 それ以外の
 * 文が付いていれば通常の発言として扱う (null)。
 */
export function parseHoldCommand(text: string): HoldCommand | null {
  const word = text.trim().replace(/[。．.!！]+$/u, "").trim();
  if (word === "採用") return "adopt";
  if (word === "破棄") return "discard";
  return null;
}
