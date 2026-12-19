/**
 * HTTP の起動要求から起点 (`origin`) を決め、個人契約で断るときの応答を作る (src/personal-contract/launch-actor.ts の写し)。
 *
 * - 管理トークンはヘッダー `x-concordia-admin-token` (T5)。一致すれば持ち主の WebUI の操作。
 * - 行為者は body の `requester_discord_user_id` / `requester_slack_user_id`。内部トークン (Bot の adapter だけが持つ、
 *   src/shared/internal-actor-token.ts) を付けた要求からだけ受け、持ち主の判定を引き直す。トークンが無い要求の行為者は
 *   受けずに断る (`internal_actor_token_required`)。
 * - 連合の拠点の起動は body.launch_via = "federation"。
 * - リモート呼び出し元トークン (`x-concordia-remote-caller`、src/shared/remote-caller-token.ts) は、呼ぶ側が
 *   `acceptRemoteCaller: true` を渡した口 (セッションの起動) でだけ見る。一致すれば本人のリモート MCP からの操作。
 *
 * 断るとき、行為者も連合の印も無く管理トークンが「無い・違う」なら、WebUI がトークンの入力を求め直せるように
 * T5 と同じエラー (`admin_token_required` / `admin_token_mismatch`) で返す。
 */

import type { Context } from "hono";
import { ADMIN_TOKEN_HEADER, decideAdminActor, type AdminActorDecision } from "../admin/admin-actor.js";
import type { InputAuthorityResolver } from "../staff/owner-principal.js";
import { INTERNAL_ACTOR_TOKEN_HEADER, internalActorVerified } from "../shared/internal-actor-token.js";
import { REMOTE_CALLER_TOKEN_HEADER, remoteCallerVerified } from "../shared/remote-caller-token.js";
import {
  isFederationLaunch,
  readLaunchActor,
  resolveLaunchOrigin,
  type LaunchActorClaim,
} from "../personal-contract/launch-actor.js";
import type { LaunchOrigin } from "../personal-contract/launch-origin.js";

export interface LaunchOriginRequestDeps {
  adminActorToken?: string | null;
  /** 内部トークン。未設定なら行為者を受けない (fail-closed)。 */
  internalActorToken?: string | null;
  inputAuthority?: InputAuthorityResolver;
  /** リモート呼び出し元トークン。未設定なら受けない (fail-closed)。 */
  remoteCallerToken?: string | null;
}

export interface RequestLaunchOrigin {
  origin: LaunchOrigin;
  actor: LaunchActorClaim | null;
  federation: boolean;
  token: AdminActorDecision;
  /** 行為者を名乗ったが内部トークンが無い・違うので受けなかった。 */
  actorRejected: boolean;
  /** リモート呼び出し元トークンが一致した (本人のリモート MCP からの起動)。 */
  remoteCaller: boolean;
}

export function requestLaunchOrigin(
  c: Context,
  body: Record<string, unknown> | null | undefined,
  deps: LaunchOriginRequestDeps,
  options: { acceptActor?: boolean; acceptRemoteCaller?: boolean } = {},
): RequestLaunchOrigin {
  const presented = c.req.header(ADMIN_TOKEN_HEADER)?.trim() || null;
  const token = decideAdminActor(presented, deps.adminActorToken ?? null);
  const claimedActor = options.acceptActor === false ? null : readLaunchActor(body);
  const internal = internalActorVerified(c.req.header(INTERNAL_ACTOR_TOKEN_HEADER), deps.internalActorToken);
  const actor = claimedActor && internal ? claimedActor : null;
  const federation = isFederationLaunch(body);
  const remoteCaller = options.acceptRemoteCaller === true
    && remoteCallerVerified(c.req.header(REMOTE_CALLER_TOKEN_HEADER), deps.remoteCallerToken);
  // 本人の券 (ownerTicketId) は Concordia 内部経路だけで渡すため、HTTP body/header からは一切読まない (CC-UL-INV-02/05)。
  const origin = resolveLaunchOrigin({
    federation,
    adminTokenVerified: token.allowed,
    remoteCallerVerified: remoteCaller,
    actor,
    authority: deps.inputAuthority,
  });
  return { origin, actor, federation, token, actorRejected: claimedActor !== null && !internal, remoteCaller };
}

/** 個人契約で断ったときの応答。 */
export function launchRefusalResponse(c: Context, resolved: RequestLaunchOrigin, refusal: string) {
  if (resolved.actorRejected) return c.json({ error: "internal_actor_token_required", reason: refusal }, 403);
  if (!resolved.actor && !resolved.federation && !resolved.token.allowed) {
    if (resolved.token.reason === "missing") return c.json({ error: "admin_token_required", reason: refusal }, 401);
    if (resolved.token.reason === "mismatch") return c.json({ error: "admin_token_mismatch", reason: refusal }, 403);
  }
  return c.json({ error: refusal }, 403);
}
