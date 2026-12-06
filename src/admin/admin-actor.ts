/**
 * 管理操作 (設定の更新・社員名簿の更新) を行う人の確認 (設計 v0.3 第 1 部 §6「認可の規則」)。
 *
 * Cc のローカル HTTP API は loopback に開いており、 AI セッション (Lictor 経由の子プロセス) も
 * 同じ口を呼べる。 設定と名簿は権限の正本なので、 AI セッションからは書き換えられない面に限る。
 * 本人だけが知る管理トークンを要求し、 一致したときだけ通す。
 *
 * - トークンが Cc に設定されていなければ全て断る (fail-closed)。
 * - 比較は定数時間 (両辺を SHA-256 にしてから比べ、 長さの違いでも早く返らない)。
 *
 * 判定は純関数。 env の読み出しは admin-token-env.ts、 HTTP への写しは api/admin-actor-guard.ts。
 */

import { createHash, timingSafeEqual } from "node:crypto";

/** 管理トークンを受けるヘッダー。 */
export const ADMIN_TOKEN_HEADER = "x-concordia-admin-token";

export type AdminActorDecision =
  | { allowed: true }
  | { allowed: false; reason: "not_configured" | "missing" | "mismatch" };

function sha256(value: string): Buffer {
  return createHash("sha256").update(value, "utf8").digest();
}

/**
 * 要求が持ってきた管理トークンを判定する。
 * @param presented ヘッダーの値 (前後の空白は落としてから渡す)。 無ければ null。
 * @param configured Cc に設定された管理トークン。 未設定なら null。
 */
export function decideAdminActor(presented: string | null, configured: string | null): AdminActorDecision {
  if (!configured) return { allowed: false, reason: "not_configured" };
  if (!presented) return { allowed: false, reason: "missing" };
  return timingSafeEqual(sha256(presented), sha256(configured))
    ? { allowed: true }
    : { allowed: false, reason: "mismatch" };
}
