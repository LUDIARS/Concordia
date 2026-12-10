/**
 * セッションが個人契約 (CLI ログイン) で動いているかの判定 (純関数)。
 *
 * 個人契約ではないのは、API で動かす相談 (consult-api。T9b、組織名義のキー) と、Cc が別アカウントの印
 * (metadata.account = separate) を付けたセッションだけ。宛先が見つからないときは個人契約として扱う (fail-closed)。
 *
 * @implements spec/feature/personal-contract-auto-stop.md
 */
import { CONSULT_API_PROVIDER } from "../consultation/api/consult-api-session.js";
import { readSessionAccount } from "../conversation-hold/hold-policy.js";
import { isLictorWrapped } from "../api/sessions/inject-receiver-policy.js";
import type { SessionRow } from "../shared/types.js";

export function sessionRunsOnPersonalContract(session: Pick<SessionRow, "provider" | "metadata"> | null | undefined): boolean {
  if (!session) return true;
  if (session.provider === CONSULT_API_PROVIDER) return false;
  return readSessionAccount(session.metadata) !== "separate";
}

/**
 * inject の関所 (個人契約の自動入力の停止) を掛けない宛先か。
 *
 * 個人契約でないセッションに加えて、Lictor に接続したセッション (metadata.wrapped_by = lictor。
 * 端末を包む wrap と、Remote Control のセッションへの後付け attach の両方) は正規の経路として通す
 * (2026-12-10 持ち主の判断)。宛先が見つからないときは関所を掛ける (fail-closed)。
 */
export function sessionExemptFromInjectGate(session: Pick<SessionRow, "provider" | "metadata"> | null | undefined): boolean {
  if (!session) return false;
  return !sessionRunsOnPersonalContract(session) || isLictorWrapped(session.metadata);
}
