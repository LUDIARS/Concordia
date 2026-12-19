/**
 * 起動の提案 (launch_proposals) から券の発行・司令塔の起動を呼ぶための単一の口 (interface)。
 *
 * 設計決定 (6b93bc6bf):
 * 提案・カードのコード (`LaunchProposalsService`) は、券の保存先 (`OwnerTicketsRepo`) や
 * 起動の実装 (`spawnSession` / `recordPendingDelegationSpawn`) を直接触らず、
 * この 1 つの口だけを通して呼ぶ (将来、口の向こうを Nexus へ差し替えられるようにする)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 役割の分担
 */

import type { DbTransaction } from "../db/port/types.js";
import type { LaunchOrigin } from "../personal-contract/launch-origin.js";
import type { OwnerTicketEvidence, OwnerTicketIssuedVia } from "../personal-contract/owner-ticket.js";
import type {
  LaunchCommander,
  LaunchProposalKind,
  LaunchTarget,
} from "./proposal-domain.js";

export interface IssueProposalTicketInput {
  readonly proposalId: string;
  readonly proposalKind: LaunchProposalKind;
  readonly requestId: string;
  readonly issuedBy: string;
  readonly issuedVia?: OwnerTicketIssuedVia;
  readonly evidence: OwnerTicketEvidence;
  readonly project: string | null;
  readonly nowMs: number;
}

export interface IssueProposalTicketResult {
  readonly ticketId: string;
  readonly created: boolean;
}

export interface LaunchCommanderInput {
  readonly proposalId: string;
  readonly ticketId: string;
  readonly commander: LaunchCommander;
  readonly target: LaunchTarget;
  readonly project: string | null;
  readonly title: string;
  readonly prompt: string;
  readonly ownerEntry?: string | null;
}

export interface LaunchCommanderOk {
  readonly ok: true;
  readonly launchedSessionId: string | null;
  readonly spawnId: string;
  readonly launchOrigin: LaunchOrigin;
  readonly replayed: boolean;
}

export interface LaunchCommanderFailed {
  readonly ok: false;
  readonly error: string;
}

export type LaunchCommanderResult = LaunchCommanderOk | LaunchCommanderFailed;

export interface ProposalLaunchPort {
  /** 呼び出し側の書き込みトランザクション内で本人の券を作成・使用済みにする。 */
  issueAndConsumeTicket(
    input: IssueProposalTicketInput,
    tx: DbTransaction,
  ): Promise<IssueProposalTicketResult>;

  /** 使用済みの券で司令塔を 1 回だけ起動する (起点は券により `self`)。 */
  launchCommanderWithTicket(
    input: LaunchCommanderInput,
  ): Promise<LaunchCommanderResult>;
}
