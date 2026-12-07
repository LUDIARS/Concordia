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
import type { SessionRow } from "../shared/types.js";

export function sessionRunsOnPersonalContract(session: Pick<SessionRow, "provider" | "metadata"> | null | undefined): boolean {
  if (!session) return true;
  if (session.provider === CONSULT_API_PROVIDER) return false;
  return readSessionAccount(session.metadata) !== "separate";
}
