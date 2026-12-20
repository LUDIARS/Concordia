/**
 * 自己管理の拠点への提案転送および拠点からの状態返送に関する純粋ドメインポリシー (段 8)。
 *
 * - `decideSiteProposalForward`: 実行先に拠点 (`site:<site_id>`) を選んだときの本社側遷移判定。
 *   `pending` / `launch_failed` は `forward` (本社側では券を作らず起動もしない)、
 *   同一拠点の `site_pending` や `approved` / `launched` は `replay`、別拠点や終端状態は `conflict`。
 * - `decideHqProposalStatusUpdate`: 拠点から届いた `proposal-status` を本社提案へ反映するかの判定。
 *   転送先 (`target_site_id`) と一致する拠点のみ受理し、終端状態からの巻き戻しを拒否し、
 *   本社の券を一切発行・付与しない (CC-UL-INV-19 / CC-UL-INV-20)。
 * - `listLaunchExecutionTargets`: 実装カードに表示する実行先一覧 (本社 PC + 評価済み拠点一覧)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 実行先: 自己管理の拠点
 */

import type { FederationProposalStatusFrame } from "../federation/protocol.js";
import type { SiteExecutionTargetOption } from "../federation/site-proposal-policy.js";
import { LOCAL_LAUNCH_TARGET, type LaunchProposal, type LaunchProposalState } from "./proposal-domain.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:85a46c71 */
import augurContract_6b6686e5 from './site-status-update.contract.js'; /* augur-inject:contract-predicate:14583a9f */
import augurContract_2fd8a30c from './site-forward-transition.contract.js'; /* augur-inject:contract-predicate:1cf2b846 */

export type SiteProposalForwardDecision =
  | { readonly action: "forward" }
  | { readonly action: "replay" }
  | { readonly action: "conflict"; readonly state: LaunchProposalState };

export type HqProposalStatusUpdateDecision =
  | {
    readonly apply: true;
    readonly nextState: LaunchProposalState;
    readonly siteProposalId: string;
    readonly launchError: string | null;
    readonly dismissReason: string | null;
    readonly createsHqTicket: false;
  }
  | {
    readonly apply: false;
    readonly reason: "site_mismatch" | "already_terminal" | "not_forwarded" | "invalid_transition";
    readonly createsHqTicket: false;
  };

const TERMINAL_STATES: ReadonlySet<LaunchProposalState> = new Set([
  "launched",
  "dismissed",
  "expired",
]);

/**
 * 実行先として拠点 (`site:<siteId>`) を指定したときの遷移判定 (純関数)。
 * 本社 PC へのフォールバックは一切行わない。
 */
export function decideSiteProposalForward(
  current: Pick<LaunchProposal, "state" | "target_site_id">,
  siteId: string,
): SiteProposalForwardDecision {
  switch (current.state) {
    case "pending":
    case "launch_failed":
      return { action: "forward" };
    case "site_pending":
      return current.target_site_id === siteId
        ? { action: "replay" }
        : { action: "conflict", state: current.state };
    case "approved":
    case "launched":
      return { action: "replay" };
    case "dismissed":
    case "expired":
      return { action: "conflict", state: current.state };
  }
}
// @ts-expect-error augur-inject
decideSiteProposalForward = contract(decideSiteProposalForward, { ...augurContract_2fd8a30c, contractId: 'federation-site-target-C-2404', mode: 'observe', sample: 1, where: 'src/launch-proposals/site-target-policy.ts:49', rule: 'contract-wrap', id: '2fd8a30c' }); /* augur-inject:contract-wrap:2fd8a30c */

/**
 * 拠点から届いた `proposal-status` を本社提案へ反映するかの判定 (純関数)。
 * 転送先の拠点以外からの通知・終端状態からの巻き戻しは拒否し、本社の券は一切作らない。
 */
export function decideHqProposalStatusUpdate(
  current: Pick<LaunchProposal, "state" | "target_site_id">,
  report: Pick<FederationProposalStatusFrame, "site_proposal_id" | "state" | "error" | "dismiss_reason">,
  senderSiteId: string,
): HqProposalStatusUpdateDecision {
  if (!current.target_site_id || current.target_site_id !== senderSiteId) {
    return { apply: false, reason: "site_mismatch", createsHqTicket: false };
  }
  if (TERMINAL_STATES.has(current.state)) {
    return { apply: false, reason: "already_terminal", createsHqTicket: false };
  }
  if (current.state === "pending") {
    return { apply: false, reason: "not_forwarded", createsHqTicket: false };
  }

  switch (report.state) {
    case "pending":
      if (current.state !== "site_pending") {
        return { apply: false, reason: "invalid_transition", createsHqTicket: false };
      }
      return {
        apply: true,
        nextState: "site_pending",
        siteProposalId: report.site_proposal_id,
        launchError: null,
        dismissReason: null,
        createsHqTicket: false,
      };
    case "approved":
      if (current.state !== "site_pending" && current.state !== "launch_failed") {
        return { apply: false, reason: "invalid_transition", createsHqTicket: false };
      }
      return {
        apply: true,
        nextState: "approved",
        siteProposalId: report.site_proposal_id,
        launchError: null,
        dismissReason: null,
        createsHqTicket: false,
      };
    case "launched":
      return {
        apply: true,
        nextState: "launched",
        siteProposalId: report.site_proposal_id,
        launchError: null,
        dismissReason: null,
        createsHqTicket: false,
      };
    case "launch_failed": {
      const error = typeof report.error === "string" && report.error.trim()
        ? report.error.trim().slice(0, 1_000)
        : "site commander launch failed";
      return {
        apply: true,
        nextState: "launch_failed",
        siteProposalId: report.site_proposal_id,
        launchError: error,
        dismissReason: null,
        createsHqTicket: false,
      };
    }
    case "dismissed": {
      const dismissReason = typeof report.dismiss_reason === "string" && report.dismiss_reason.trim()
        ? report.dismiss_reason.trim().slice(0, 1_000)
        : null;
      return {
        apply: true,
        nextState: "dismissed",
        siteProposalId: report.site_proposal_id,
        launchError: null,
        dismissReason,
        createsHqTicket: false,
      };
    }
    case "expired":
      if (current.state !== "site_pending") {
        return { apply: false, reason: "invalid_transition", createsHqTicket: false };
      }
      return {
        apply: true,
        nextState: "expired",
        siteProposalId: report.site_proposal_id,
        launchError: null,
        dismissReason: null,
        createsHqTicket: false,
      };
  }
}
// @ts-expect-error augur-inject
decideHqProposalStatusUpdate = contract(decideHqProposalStatusUpdate, { ...augurContract_6b6686e5, contractId: 'federation-site-target-C-2403', mode: 'observe', sample: 1, where: 'src/launch-proposals/site-target-policy.ts:74', rule: 'contract-wrap', id: '6b6686e5' }); /* augur-inject:contract-wrap:6b6686e5 */

export const HQ_PC_EXECUTION_TARGET: SiteExecutionTargetOption = {
  target: LOCAL_LAUNCH_TARGET,
  kind: "hq-pc",
  label: "本社 PC (hq-pc)",
  site_id: null,
  selectable: true,
  reason: null,
};

/** 実装カードに表示する実行先一覧 (本社 PC + 登録拠点の評価結果)。 */
export function listLaunchExecutionTargets(
  siteTargets: readonly SiteExecutionTargetOption[],
): SiteExecutionTargetOption[] {
  return [HQ_PC_EXECUTION_TARGET, ...siteTargets];
}
