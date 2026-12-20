/**
 * 自己管理の拠点を実行先にする判定・フレーム組み立て (純関数のみ)。
 *
 * - `evaluateSiteExecutionTarget`: active・接続中・本社と拠点の持ち主が一致する拠点だけを
 *   選択可能 (`selectable: true`) にする。未接続・持ち主不明・持ち主不一致・失効拠点は必ず不可とする。
 * - `buildProposalOfferFrame`: 本社 → 拠点へ渡す `proposal-offer` フレーム (依頼の通知のみ。
 *   本社の券や起動指令・`cwd` は一切載せない、CC-UL-INV-19 / CC-UL-INV-20)。
 * - `buildProposalStatusFrame`: 拠点 → 本社へ返す `proposal-status` フレーム (状態のみ。秘密値は伏せる)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 実行先: 自己管理の拠点
 */

import { redactFederationText } from "./federation-redact.js";
import {
  SITE_ID_PATTERN,
  type FederationProposalOfferCommander,
  type FederationProposalOfferFrame,
  type FederationProposalOfferKind,
  type FederationProposalOfferStage,
  type FederationProposalStatusFrame,
  type FederationProposalStatusState,
} from "./protocol.js";
import type { FederationActor } from "./site-actor.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:7f48df6c */
import augurContract_bca226cb from './site-proposal-target.contract.js'; /* augur-inject:contract-predicate:3b829c0c */
import augurContract_1580f804 from './site-proposal-offer.contract.js'; /* augur-inject:contract-predicate:1e7d5112 */

export const SITE_TARGET_PREFIX = "site:";

export type SiteExecutionTargetReason =
  | "site_inactive"
  | "site_disconnected"
  | "hq_owner_unknown"
  | "site_owner_unknown"
  | "owner_mismatch";

export interface SiteExecutionTargetOption {
  readonly target: "hq-pc" | `site:${string}`;
  readonly kind: "hq-pc" | "site";
  readonly label: string;
  readonly site_id: string | null;
  readonly selectable: boolean;
  readonly reason: SiteExecutionTargetReason | null;
}

export interface EvaluateSiteExecutionTargetInput {
  readonly site: {
    readonly site_id: string;
    readonly name: string | null;
    readonly status: string;
  };
  readonly connected: boolean;
  readonly hqOwners: readonly FederationActor[];
  readonly siteOwners: readonly FederationActor[] | null;
}

export function formatSiteTarget(siteId: string): `site:${string}` {
  return `${SITE_TARGET_PREFIX}${siteId}`;
}

export function parseSiteTarget(raw: string): string | null {
  if (!raw.startsWith(SITE_TARGET_PREFIX)) return null;
  const siteId = raw.slice(SITE_TARGET_PREFIX.length);
  return SITE_ID_PATTERN.test(siteId) ? siteId : null;
}

function ownerKey(actor: FederationActor): string {
  return `${actor.platform}:${actor.user_id.trim()}`;
}

/**
 * 登録拠点が「実装カードの実行先」として選択可能かを判定する純関数。
 * active かつ接続中かつ本社・拠点の持ち主が一致する拠点だけを `selectable: true` にする。
 */
export function evaluateSiteExecutionTarget(
  input: EvaluateSiteExecutionTargetInput,
): SiteExecutionTargetOption {
  const displayName = input.site.name?.trim() || input.site.site_id;
  const base = {
    target: formatSiteTarget(input.site.site_id),
    kind: "site" as const,
    label: displayName === input.site.site_id ? displayName : `${displayName} (${input.site.site_id})`,
    site_id: input.site.site_id,
  };

  if (input.site.status !== "active") {
    return { ...base, selectable: false, reason: "site_inactive" };
  }
  if (!input.connected) {
    return { ...base, selectable: false, reason: "site_disconnected" };
  }
  if (input.hqOwners.length === 0) {
    return { ...base, selectable: false, reason: "hq_owner_unknown" };
  }
  if (!input.siteOwners || input.siteOwners.length === 0) {
    return { ...base, selectable: false, reason: "site_owner_unknown" };
  }
  const hqSet = new Set(input.hqOwners.map(ownerKey));
  const matched = input.siteOwners.every((owner) => hqSet.has(ownerKey(owner)));
  if (!matched) {
    return { ...base, selectable: false, reason: "owner_mismatch" };
  }
  return { ...base, selectable: true, reason: null };
}
// @ts-expect-error augur-inject
evaluateSiteExecutionTarget = contract(evaluateSiteExecutionTarget, { ...augurContract_bca226cb, contractId: 'federation-site-target-C-2401', mode: 'observe', sample: 1, where: 'src/federation/site-proposal-policy.ts:72', rule: 'contract-wrap', id: 'bca226cb' }); /* augur-inject:contract-wrap:bca226cb */

export interface BuildProposalOfferInput {
  readonly hqProposalId: string;
  readonly kind: FederationProposalOfferKind;
  readonly project: string | null;
  readonly title: string;
  readonly body: string;
  readonly taskReference: string | null;
  readonly originRef: string | null;
  readonly issuer: string | null;
  readonly suggestedStages?: readonly FederationProposalOfferStage[] | null;
  readonly suggestedCommander?: FederationProposalOfferCommander | null;
  readonly note?: string | null;
  readonly expiresAt: number;
}

/**
 * 本社 → 拠点へ渡す `proposal-offer` フレームを組み立てる純関数。
 * 依頼の通知のみを載せ、本社の券 (`ticket_id` / `owner_ticket`)・起動指令・`cwd` は一切含めない。
 */
export function buildProposalOfferFrame(
  input: BuildProposalOfferInput,
): Omit<FederationProposalOfferFrame, "v"> {
  return {
    type: "proposal-offer",
    hq_proposal_id: input.hqProposalId,
    kind: input.kind,
    ...(input.project ? { project: input.project } : { project: null }),
    title: input.title,
    body: input.body,
    ...(input.taskReference ? { task_reference: input.taskReference } : { task_reference: null }),
    ...(input.originRef ? { origin_ref: input.originRef } : { origin_ref: null }),
    ...(input.issuer ? { issuer: input.issuer } : { issuer: null }),
    ...(input.suggestedStages && input.suggestedStages.length > 0
      ? { suggested_stages: [...input.suggestedStages] }
      : {}),
    ...(input.suggestedCommander ? { suggested_commander: input.suggestedCommander } : {}),
    ...(input.note ? { note: input.note } : { note: null }),
    expires_at: Math.floor(input.expiresAt),
  };
}
// @ts-expect-error augur-inject
buildProposalOfferFrame = contract(buildProposalOfferFrame, { ...augurContract_1580f804, contractId: 'federation-site-target-C-2402', mode: 'observe', sample: 1, where: 'src/federation/site-proposal-policy.ts:122', rule: 'contract-wrap', id: '1580f804' }); /* augur-inject:contract-wrap:1580f804 */

export interface BuildProposalStatusInput {
  readonly hqProposalId: string;
  readonly siteProposalId: string;
  readonly state: FederationProposalStatusState;
  readonly error?: string | null;
  readonly dismissReason?: string | null;
  readonly updatedAt: number;
}

/**
 * 拠点 → 本社へ返す `proposal-status` フレームを組み立てる純関数。
 * 状態と伏せ字済みの理由のみを載せ、拠点の券やセッション秘密値は含めない。
 */
export function buildProposalStatusFrame(
  input: BuildProposalStatusInput,
): Omit<FederationProposalStatusFrame, "v"> {
  const safeError = input.error?.trim()
    ? redactFederationText(input.error.trim()).slice(0, 1_000)
    : null;
  const safeDismissReason = input.dismissReason?.trim()
    ? redactFederationText(input.dismissReason.trim()).slice(0, 1_000)
    : null;

  return {
    type: "proposal-status",
    hq_proposal_id: input.hqProposalId,
    site_proposal_id: input.siteProposalId,
    state: input.state,
    ...(safeError !== null ? { error: safeError } : { error: null }),
    ...(safeDismissReason !== null ? { dismiss_reason: safeDismissReason } : { dismiss_reason: null }),
    updated_at: Math.floor(input.updatedAt),
  };
}
