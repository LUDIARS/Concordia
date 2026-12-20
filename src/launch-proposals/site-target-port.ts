/**
 * `LaunchProposalsService` から連合拠点への実行先一覧取得・検証・提案転送を行うための小さなポート。
 *
 * `launch-proposals` が `federation/runtime.ts` に直接依存しないための分離境界。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 実行先: 自己管理の拠点
 */

import type { FederationProposalOfferFrame } from "../federation/protocol.js";
import type { SiteExecutionTargetOption } from "../federation/site-proposal-policy.js";

export type CheckSiteTargetResult =
  | { readonly ok: true; readonly siteId: string; readonly siteName: string }
  | { readonly ok: false; readonly reason: string };

export interface LaunchProposalSiteTargetPort {
  listSiteTargets(): readonly SiteExecutionTargetOption[];
  checkSiteTarget(siteId: string): CheckSiteTargetResult;
  sendProposalOffer(siteId: string, offer: Omit<FederationProposalOfferFrame, "v">): boolean;
}
