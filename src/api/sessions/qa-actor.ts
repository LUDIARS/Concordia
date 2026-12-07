/**
 * 許可応答 (`permission-response`) と質問への回答 (`answer-question`) の HTTP の受け口で、行為者を確かめる (純関数)。
 *
 * - 管理トークン (T5) が一致する要求は WebUI の持ち主の操作として受ける。
 * - 内部トークンが一致する要求 (Discord・Slack の Bot) は、宛先が個人契約のセッションなら、押した人 (actor) が持ち主のときだけ受ける。
 * - どちらも無ければ断る。管理トークンが無いときは 401 `admin_token_required` (WebUI がトークンを求め直せるように)。
 *
 * @implements spec/feature/personal-contract-auto-stop.md §許可応答と回答の受け口
 */
import { decideAdminActor } from "../../admin/admin-actor.js";
import { internalActorVerified } from "../../shared/internal-actor-token.js";
import { isOwnerBy, type InputAuthorityResolver, type OwnerPlatform } from "../../staff/owner-principal.js";

export interface QaActorInput {
  /** 要求に付いた管理トークン (`x-concordia-admin-token`)。 */
  adminToken: string | null;
  adminActorToken: string | null;
  /** 要求に付いた内部トークン (`x-concordia-internal-token`)。 */
  internalToken: string | null | undefined;
  internalActorToken: string | null | undefined;
  /** 宛先が個人契約 (CLI ログイン) で動いているか。 */
  targetRunsOnPersonalContract: boolean;
  /** Bot が付けた押した人 (内部トークン付きの要求でだけ意味を持つ)。 */
  actor: { platform: OwnerPlatform; user_id: string } | null;
  authority: InputAuthorityResolver | undefined;
}

export type QaActorRefusal = { status: 401 | 403; error: string };

export function qaActorRefusal(input: QaActorInput): QaActorRefusal | null {
  const admin = decideAdminActor(input.adminToken, input.adminActorToken);
  if (admin.allowed) return null;
  if (internalActorVerified(input.internalToken ?? undefined, input.internalActorToken)) {
    if (!input.targetRunsOnPersonalContract) return null;
    if (!input.actor) return { status: 403, error: "personal_contract_actor_required" };
    return isOwnerBy(input.authority, input.actor.platform, input.actor.user_id)
      ? null
      : { status: 403, error: "personal_contract_actor_not_owner" };
  }
  if (input.internalToken) return { status: 403, error: "internal_actor_token_required" };
  if (!input.adminToken) return { status: 401, error: "admin_token_required" };
  return { status: 403, error: admin.reason === "mismatch" ? "admin_token_mismatch" : "admin_token_not_configured" };
}
