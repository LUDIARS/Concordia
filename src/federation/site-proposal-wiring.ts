/**
 * 連合ランタイムと `LaunchProposalsService` を結ぶ配線層 (段 8)。
 *
 * - `createFederationSiteTargetPort`: `LaunchProposalsService` が `federation/runtime.ts` を
 *   直接 import せずに拠点一覧・検証・提案転送を呼ぶための最小ポートアダプタ。
 * - `wireFederationLaunchProposals`:
 *   - 本社側: 拠点からの `proposal-status` を `applySiteProposalStatus` へ接続する。
 *   - 拠点側: 本社からの `proposal-offer` を `acceptHqProposalOffer` へ接続し、
 *     拠点側の提案状態変化を `proposal-status` として本社へ返送するフックを提供する。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 実行先: 自己管理の拠点
 */

import type {
  FederationProposalOfferFrame,
  FederationProposalStatusFrame,
  FederationProposalStatusState,
} from "./protocol.js";
import {
  buildProposalStatusFrame,
  type SiteExecutionTargetOption,
} from "./site-proposal-policy.js";
import type { LaunchProposal } from "../launch-proposals/proposal-domain.js";
import type {
  CheckSiteTargetResult,
  LaunchProposalSiteTargetPort,
} from "../launch-proposals/site-target-port.js";

/** runtime.ts を直接 import しないための最小ポート (module-runtime-composition-only)。 */
export interface FederationProposalBridgePort {
  listProposalSiteTargets(): SiteExecutionTargetOption[];
  checkProposalSiteTarget(siteId: string): CheckSiteTargetResult;
  sendProposalOffer(siteId: string, offer: Omit<FederationProposalOfferFrame, "v">): boolean;
  setHqProposalStatusHandler(handler: ((siteId: string, status: FederationProposalStatusFrame) => void) | null): void;
  setSiteProposalOfferHandler(handler: ((offer: FederationProposalOfferFrame) => void) | null): void;
  sendProposalStatus(status: Omit<FederationProposalStatusFrame, "v">): boolean;
  isSiteRole(): boolean;
}

export interface LaunchProposalsBridgeTarget {
  acceptHqProposalOffer(offer: FederationProposalOfferFrame): Promise<unknown>;
  applySiteProposalStatus(senderSiteId: string, status: FederationProposalStatusFrame): Promise<unknown>;
}

const REPORTABLE_SITE_STATES: ReadonlySet<string> = new Set<FederationProposalStatusState>([
  "pending",
  "approved",
  "launched",
  "launch_failed",
  "dismissed",
  "expired",
]);

function isReportableSiteState(state: string): state is FederationProposalStatusState {
  return REPORTABLE_SITE_STATES.has(state);
}

export function createFederationSiteTargetPort(
  federation: Pick<
    FederationProposalBridgePort,
    "listProposalSiteTargets" | "checkProposalSiteTarget" | "sendProposalOffer"
  >,
): LaunchProposalSiteTargetPort {
  return {
    listSiteTargets: () => federation.listProposalSiteTargets(),
    checkSiteTarget: (siteId) => federation.checkProposalSiteTarget(siteId),
    sendProposalOffer: (siteId, offer) => federation.sendProposalOffer(siteId, offer),
  };
}

/** 拠点側で提案の状態が変わったときに本社へ `proposal-status` を送るコールバックを作る。 */
export function createSiteProposalStatusNotifier(
  federation: Pick<FederationProposalBridgePort, "isSiteRole" | "sendProposalStatus">,
  log: { warn(message: string): void },
): (proposal: LaunchProposal) => void {
  return (proposal) => {
    if (!proposal.hq_proposal_id) return;
    if (!federation.isSiteRole()) return;
    if (!isReportableSiteState(proposal.state)) return;
    const sent = federation.sendProposalStatus(
      buildProposalStatusFrame({
        hqProposalId: proposal.hq_proposal_id,
        siteProposalId: proposal.id,
        state: proposal.state,
        error: proposal.launch_error,
        dismissReason: proposal.dismiss_reason,
        updatedAt: proposal.updated_at,
      }),
    );
    if (!sent) {
      log.warn(
        `federation proposal status could not be delivered to HQ hq_proposal=${proposal.hq_proposal_id} site_proposal=${proposal.id} state=${proposal.state}`,
      );
    }
  };
}

/** 本社側の `proposal-status` 受信と拠点側の `proposal-offer` 受信を `LaunchProposalsService` へ接続する。 */
export function wireFederationLaunchProposals(input: {
  federation: Pick<
    FederationProposalBridgePort,
    "setHqProposalStatusHandler" | "setSiteProposalOfferHandler"
  >;
  launchProposals: LaunchProposalsBridgeTarget;
  log: { warn(message: string): void };
}): { stop(): void } {
  input.federation.setHqProposalStatusHandler((siteId, status) => {
    void input.launchProposals.applySiteProposalStatus(siteId, status).catch((err) => {
      input.log.warn(
        `federation proposal status apply failed site=${siteId} hq_proposal=${status.hq_proposal_id}: ${err instanceof Error ? err.message : String(err)}`,
      );
    });
  });
  input.federation.setSiteProposalOfferHandler((offer) => {
    void input.launchProposals.acceptHqProposalOffer(offer).catch((err) => {
      input.log.warn(
        `federation proposal offer accept failed hq_proposal=${offer.hq_proposal_id}: ${err instanceof Error ? err.message : String(err)}`,
      );
    });
  });
  return {
    stop() {
      input.federation.setHqProposalStatusHandler(null);
      input.federation.setSiteProposalOfferHandler(null);
    },
  };
}
