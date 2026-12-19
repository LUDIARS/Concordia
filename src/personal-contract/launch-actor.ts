/**
 * 起動を求めた要求の起点 (`origin`) を、要求が持ってきた行為者の証拠から決める純関数。
 *
 * ルートは自分で `self` を付けない。入口の adapter (Discord・Slack・WebUI) が行為者を渡し、ここで
 * 持ち主の判定を引き直して、持ち主と確かめられたときだけ `self` にする (設計 v0.4 第 1 部 §6)。
 *
 *  - 連合の拠点からの起動 (`federation`) は、ほかの証拠があっても `other`。
 *  - 管理トークン (T5 の `x-concordia-admin-token`) が一致した要求は、持ち主の WebUI の操作として `self`。
 *  - リモート呼び出し元トークン (src/shared/remote-caller-token.ts) が一致した要求は、本人のリモート MCP (Duet)
 *    からの操作として `self` (K.M. さん 2026-12-12)。受けるのは起動の口だけ (呼ぶ側が `remoteCallerVerified` を渡す)。
 *  - Discord・Slack の行為者 ID を持ち主の判定器 (owner-principal) で引き、`owner` なら `self`。
 *    持ち主でない人の起動は `other`。
 *  - 行為者が分からない要求 (AI セッションや自動処理が API を叩いたもの) は `self-automation`。
 *
 * 注: Cc の HTTP API には利用者ごとの認証がまだ無い (C8)。Discord・Slack の行為者 ID は API を直接叩けば
 * 名乗れる。gateway が認証した ID を入口が渡す前提で、ID の詐称は C8 で塞ぐ。管理トークンはこの限りでない。
 *
 * @implements spec/feature/personal-contract-auto-stop.md
 */

import type { InputAuthorityResolver, OwnerPlatform } from "../staff/owner-principal.js";
import type { LaunchOrigin } from "./launch-origin.js";
import { isValidOwnerTicketId } from "./owner-ticket.js";

/** 入口が渡す行為者 (gateway が認証した platform の利用者 ID)。 */
export interface LaunchActorClaim {
  readonly platform: OwnerPlatform;
  readonly userId: string;
}

export interface LaunchOriginEvidence {
  /** 連合の拠点から届いた起動か。 */
  readonly federation: boolean;
  /** 管理トークンが一致したか。 */
  readonly adminTokenVerified: boolean;
  /** リモート呼び出し元トークンが一致したか (起動の口だけが渡す。省略は false)。 */
  readonly remoteCallerVerified?: boolean;
  /**
   * Concordia 内部で使用済みにした本人の券 ID (spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md)。
   * HTTP の body/header からは絶対に読まない (OwnerTicketService.launchWithTicket 等、内部経路だけが渡す)。
   */
  readonly ownerTicketId?: string | null;
  /** 入口が渡した行為者。無ければ null。 */
  readonly actor: LaunchActorClaim | null;
  /** 持ち主の判定器。未注入なら誰も持ち主にならない (fail-closed)。 */
  readonly authority: InputAuthorityResolver | undefined;
}

export function resolveLaunchOrigin(evidence: LaunchOriginEvidence): LaunchOrigin {
  if (evidence.federation) return "other";
  if (evidence.adminTokenVerified) return "self";
  if (evidence.remoteCallerVerified === true) return "self";
  if (isValidOwnerTicketId(evidence.ownerTicketId)) return "self";
  if (evidence.actor) {
    return evidence.authority?.(evidence.actor.platform, evidence.actor.userId) === "owner" ? "self" : "other";
  }
  return "self-automation";
}

const DISCORD_USER_ID = /^\d{5,32}$/;
const SLACK_USER_ID = /^[UW][A-Z0-9]{2,31}$/;

/**
 * 起動要求の body から行為者を読む。Discord は `requester_discord_user_id`、Slack は `requester_slack_user_id`。
 * 形式が違う値は行為者として扱わない。両方あれば Discord を採る。
 */
export function readLaunchActor(body: Record<string, unknown> | null | undefined): LaunchActorClaim | null {
  const discord = typeof body?.requester_discord_user_id === "string" ? body.requester_discord_user_id.trim() : "";
  if (DISCORD_USER_ID.test(discord)) return { platform: "discord", userId: discord };
  const slack = typeof body?.requester_slack_user_id === "string" ? body.requester_slack_user_id.trim() : "";
  if (SLACK_USER_ID.test(slack)) return { platform: "slack", userId: slack };
  return null;
}

/** 連合の拠点の起動が付ける印 (body.launch_via)。 */
export const FEDERATION_LAUNCH_VIA = "federation";

export function isFederationLaunch(body: Record<string, unknown> | null | undefined): boolean {
  return body?.launch_via === FEDERATION_LAUNCH_VIA;
}
