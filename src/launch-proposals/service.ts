/**
 * 起動の提案 (launch_proposals) のユースケース。
 *
 * - 設計決定 (6b93bc6bf): 券の保存先 (`OwnerTicketsRepo`) や起動の実装 (`spawnSession`) を直接触らず、
 *   単一の口 (`ProposalLaunchPort`) だけを通して券発行と司令塔起動を呼ぶ。
 * - `run`: 入力検証 → 同一書き込みトランザクションで工程保存・`approved` 遷移・券発行/使用済み化 →
 *   トランザクション外で司令塔起動 → `launched` / `launch_failed` 確定 → カード同期フック呼び出し。
 * - 逐次・同時どちらの再実行でも起動は 1 回だけ (2 回目は最初の結果を返す)。
 * - 起動失敗は `launch_failed` と理由を保存し、黙って `pending` に戻さない。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable, DbTransaction } from "../db/port/types.js";
import type {
  FederationProposalOfferFrame,
  FederationProposalStatusFrame,
} from "../federation/protocol.js";
import {
  buildProposalOfferFrame,
  type SiteExecutionTargetOption,
} from "../federation/site-proposal-policy.js";
import type { LaunchOrigin } from "../personal-contract/launch-origin.js";
import { buildCommanderLaunchPrompt } from "./commander-prompt.js";
import type { ProposalLaunchPort } from "./launch-port.js";
import {
  DEFAULT_PROPOSAL_EXPIRE_DAYS,
  LaunchProposalNotFoundError,
  LaunchProposalSiteTargetUnavailableError,
  LaunchProposalStateConflictError,
  classifyLaunchOutcome,
  decideProposalRunTransition,
  normalizeCreateProposalInput,
  normalizeDismissReason,
  normalizeExpireDays,
  normalizeRunInput,
  parseSiteLaunchTarget,
  type CreateLaunchProposalInput,
  type LaunchProposal,
  type ListLaunchProposalsOptions,
  type NormalizedCreateLaunchProposalInput,
  type RunLaunchProposalInput,
} from "./proposal-domain.js";
import type {
  ApplySiteStatusUpdateInput,
  ApproveProposalInTxInput,
  CreateOrFindProposalResult,
  MarkSitePendingInTxInput,
} from "./repository.js";
import {
  decideHqProposalStatusUpdate,
  decideSiteProposalForward,
  listLaunchExecutionTargets,
} from "./site-target-policy.js";
import type { LaunchProposalSiteTargetPort } from "./site-target-port.js";

/** LaunchProposalsService が永続層へ要求する最小ポート。 */
export interface LaunchProposalsStore {
  runInTransaction<T>(fn: (tx: DbTransaction) => Promise<T>): Promise<T>;
  createOrFind(input: NormalizedCreateLaunchProposalInput, tx?: DbTransaction): Promise<CreateOrFindProposalResult>;
  findById(id: string, tx?: DbQueryable): Promise<LaunchProposal | null>;
  findBySourceKey(sourceKey: string, tx?: DbQueryable): Promise<LaunchProposal | null>;
  list(options?: ListLaunchProposalsOptions): Promise<LaunchProposal[]>;
  approveInTransaction(input: ApproveProposalInTxInput, tx: DbTransaction): Promise<LaunchProposal | null>;
  markSitePendingInTransaction?(input: MarkSitePendingInTxInput, tx: DbTransaction): Promise<LaunchProposal | null>;
  markSiteForwardFailed?(id: string, error: string, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
  applySiteStatusUpdate?(input: ApplySiteStatusUpdateInput, tx?: DbQueryable): Promise<LaunchProposal | null>;
  markLaunched(id: string, launchedSessionId: string | null, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
  markLaunchFailed(id: string, error: string, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
  dismiss(id: string, reason: string | null, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
  expirePending(nowMs: number, tx?: DbQueryable): Promise<number>;
  expirePendingAndReturn?(nowMs: number, tx?: DbQueryable): Promise<LaunchProposal[]>;
  recordLaunchedSession(id: string, sessionId: string, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
}

export interface RunLaunchProposalOutcome {
  readonly proposal: LaunchProposal;
  readonly launched: boolean;
  readonly forwarded?: boolean;
  readonly targetSiteId?: string;
  readonly replayed: boolean;
  readonly launchOrigin?: LaunchOrigin;
  readonly spawnId?: string;
  readonly error?: string;
}

export interface ApplySiteProposalStatusResult {
  readonly applied: boolean;
  readonly proposal?: LaunchProposal;
  readonly reason?: string;
}

export interface LaunchProposalsServiceOptions {
  readonly store: LaunchProposalsStore;
  readonly launchPort: ProposalLaunchPort;
  /** 自己管理の拠点を実行先にするためのポート (未注入なら本社 PC のみ選択可能)。 */
  readonly siteTargetPort?: LaunchProposalSiteTargetPort;
  readonly now?: () => number;
  readonly expireDays?: () => number;
  readonly generateRetryRequestId?: () => string;
  /** 提案が pending を抜けたあとに管制カード側を同期するための任意フック。 */
  readonly onProposalSettled?: () => Promise<void> | void;
  /** 拠点側: 本社由来の提案 (`hq_proposal_id !== null`) の状態が変わったときに本社へ返送するフック。 */
  readonly onProposalStatusChanged?: (proposal: LaunchProposal) => Promise<void> | void;
}

type TxDecision =
  | { readonly kind: "replay"; readonly proposal: LaunchProposal }
  | { readonly kind: "replay_failed"; readonly proposal: LaunchProposal }
  | { readonly kind: "launch"; readonly proposal: LaunchProposal };

export class LaunchProposalsService {
  private readonly now: () => number;
  private readonly expireDays: () => number;
  private readonly generateRetryRequestId: () => string;
  private readonly inFlightRuns = new Map<string, Promise<RunLaunchProposalOutcome>>();

  constructor(private readonly deps: LaunchProposalsServiceOptions) {
    this.now = deps.now ?? Date.now;
    this.expireDays = deps.expireDays ?? (() => DEFAULT_PROPOSAL_EXPIRE_DAYS);
    this.generateRetryRequestId = deps.generateRetryRequestId ?? (() => `retry:${randomUUID()}`);
  }

  async createOrFind(input: CreateLaunchProposalInput, tx?: DbTransaction): Promise<CreateOrFindProposalResult> {
    const normalized = normalizeCreateProposalInput(
      input,
      this.now(),
      normalizeExpireDays(this.expireDays()),
    );
    return this.deps.store.createOrFind(normalized, tx);
  }

  async findById(id: string, tx?: DbQueryable): Promise<LaunchProposal | null> {
    return this.deps.store.findById(id, tx);
  }

  async findBySourceKey(sourceKey: string, tx?: DbQueryable): Promise<LaunchProposal | null> {
    return this.deps.store.findBySourceKey(sourceKey, tx);
  }

  async list(options: ListLaunchProposalsOptions = {}): Promise<LaunchProposal[]> {
    return this.deps.store.list(options);
  }

  listTargets(): SiteExecutionTargetOption[] {
    return listLaunchExecutionTargets(this.deps.siteTargetPort?.listSiteTargets() ?? []);
  }

  /**
   * 拠点側: 本社から届いた `proposal-offer` を自分の `launch_proposals` に `pending` で積む (段 8)。
   * AI の起動も本人の券の作成も一切行わず、`source_key` で冪等に積んで現在の状態を本社へ返す。
   */
  async acceptHqProposalOffer(offer: FederationProposalOfferFrame): Promise<CreateOrFindProposalResult> {
    const nowMs = Math.floor(this.now());
    const minExpiresAt = nowMs + 60_000;
    const expiresAt = Math.max(Math.floor(offer.expires_at), minExpiresAt);
    const result = await this.createOrFind({
      kind: offer.kind,
      sourceKey: `hq-proposal:${offer.hq_proposal_id}`,
      project: offer.project ?? null,
      title: offer.title,
      body: offer.body,
      taskReference: offer.task_reference ?? null,
      preferredTarget: "hq-pc",
      originRef: offer.origin_ref ?? null,
      issuer: offer.issuer ?? null,
      hqProposalId: offer.hq_proposal_id,
      suggestedStages: offer.suggested_stages ?? null,
      suggestedCommander: offer.suggested_commander ?? null,
      initialNote: offer.note ?? null,
      nowMs,
      expiresAt,
    });
    await this.notifySettledBestEffort();
    await this.notifyStatusChangedBestEffort(result.proposal);
    return result;
  }

  /**
   * 本社側: 拠点から届いた `proposal-status` を本社提案へ反映する (段 8)。
   * 転送先と一致する拠点からの通知のみ受理し、本社の券は一切発行・付与しない。
   */
  async applySiteProposalStatus(
    senderSiteId: string,
    report: FederationProposalStatusFrame,
  ): Promise<ApplySiteProposalStatusResult> {
    if (!this.deps.store.applySiteStatusUpdate) {
      return { applied: false, reason: "store_unsupported" };
    }
    const current = await this.deps.store.findById(report.hq_proposal_id);
    if (!current) {
      return { applied: false, reason: "not_found" };
    }
    const decision = decideHqProposalStatusUpdate(current, report, senderSiteId);
    if (!decision.apply) {
      return { applied: false, reason: decision.reason };
    }
    const updated = await this.deps.store.applySiteStatusUpdate({
      id: current.id,
      targetSiteId: senderSiteId,
      expectedState: current.state,
      nextState: decision.nextState,
      siteProposalId: decision.siteProposalId,
      launchError: decision.launchError,
      dismissReason: decision.dismissReason,
      nowMs: Math.floor(this.now()),
    });
    if (!updated) {
      return { applied: false, reason: "concurrent_update" };
    }
    await this.notifySettledBestEffort();
    return { applied: true, proposal: updated };
  }

  async run(id: string, input: RunLaunchProposalInput): Promise<RunLaunchProposalOutcome> {
    // 入力検証は同時実行の合流より先に行い、不正入力 (工程 0 個・未知工程名等) を必ず 400 で断る。
    const normalized = normalizeRunInput(input);

    const active = this.inFlightRuns.get(id);
    if (active) {
      const first = await active;
      return {
        ...first,
        replayed: true,
      };
    }

    const execution = this.executeRun(id, normalized);
    this.inFlightRuns.set(id, execution);
    try {
      return await execution;
    } finally {
      if (this.inFlightRuns.get(id) === execution) {
        this.inFlightRuns.delete(id);
      }
    }
  }

  private async executeRun(
    id: string,
    normalized: ReturnType<typeof normalizeRunInput>,
  ): Promise<RunLaunchProposalOutcome> {
    const targetSiteId = parseSiteLaunchTarget(normalized.target);
    if (targetSiteId !== null) {
      return this.executeSiteForward(id, targetSiteId, normalized);
    }
    const nowMs = normalized.nowMs ?? Math.floor(this.now());

    // 同一書き込みトランザクション内で、工程保存・approved 遷移・券の発行かつ使用済み化を行う。
    const decision = await this.deps.store.runInTransaction<TxDecision>(async (tx) => {
      const current = await this.deps.store.findById(id, tx);
      if (!current) {
        throw new LaunchProposalNotFoundError(id);
      }

      const transition = decideProposalRunTransition(current);
      if (transition.action === "replay") {
        return { kind: "replay", proposal: current };
      }
      if (transition.action === "conflict") {
        throw new LaunchProposalStateConflictError(id, transition.state);
      }

      const effectiveRequestId = normalized.requestId
        ?? (current.state === "launch_failed" ? this.generateRetryRequestId() : `run:${current.id}`);

      const ticket = await this.deps.launchPort.issueAndConsumeTicket(
        {
          proposalId: current.id,
          proposalKind: current.kind,
          requestId: effectiveRequestId,
          issuedBy: normalized.issuedBy,
          ...(normalized.issuedVia !== undefined ? { issuedVia: normalized.issuedVia } : {}),
          evidence: normalized.evidence,
          project: current.project,
          nowMs,
        },
        tx,
      );

      // launch_failed に対して同じ request_id が再送された場合は使用済み失敗券で再起動しない。
      if (current.state === "launch_failed" && !ticket.created && ticket.ticketId === current.ticket_id) {
        return { kind: "replay_failed", proposal: current };
      }

      const approved = await this.deps.store.approveInTransaction(
        {
          id: current.id,
          fromStates: ["pending", "launch_failed"],
          stages: normalized.stages,
          commander: normalized.commander,
          target: normalized.target,
          note: normalized.note,
          ticketId: ticket.ticketId,
          nowMs,
        },
        tx,
      );

      if (!approved) {
        const latest = await this.deps.store.findById(id, tx);
        if (!latest) throw new LaunchProposalNotFoundError(id);
        const latestTransition = decideProposalRunTransition(latest);
        if (latestTransition.action === "replay") {
          return { kind: "replay", proposal: latest };
        }
        throw new LaunchProposalStateConflictError(id, latest.state);
      }

      return { kind: "launch", proposal: approved };
    });

    if (decision.kind === "replay") {
      return {
        proposal: decision.proposal,
        launched: decision.proposal.state === "launched",
        replayed: true,
        launchOrigin: "self",
      };
    }

    if (decision.kind === "replay_failed") {
      return {
        proposal: decision.proposal,
        launched: false,
        replayed: true,
        error: decision.proposal.launch_error ?? "commander launch failed",
      };
    }

    const approved = decision.proposal;
    await this.notifyStatusChangedBestEffort(approved);
    const prompt = buildCommanderLaunchPrompt({
      stages: normalized.stages,
      title: approved.title,
      body: approved.body,
      project: approved.project,
      taskReference: approved.task_reference,
      note: approved.run_note,
    });

    let launchResult: Awaited<ReturnType<ProposalLaunchPort["launchCommanderWithTicket"]>>;
    try {
      launchResult = await this.deps.launchPort.launchCommanderWithTicket({
        proposalId: approved.id,
        ticketId: approved.ticket_id!,
        commander: normalized.commander,
        target: normalized.target,
        project: approved.project,
        title: approved.title,
        prompt,
        ...(normalized.ownerEntry ? { ownerEntry: normalized.ownerEntry } : {}),
      });
    } catch (err) {
      launchResult = {
        ok: false,
        error: err instanceof Error ? err.message : String(err),
      };
    }

    const outcome = classifyLaunchOutcome(launchResult);
    if (outcome.nextState === "launched" && launchResult.ok) {
      const updated = (await this.deps.store.markLaunched(
        approved.id,
        launchResult.launchedSessionId,
        Math.floor(this.now()),
      )) ?? approved;
      await this.notifySettledBestEffort();
      await this.notifyStatusChangedBestEffort(updated);
      return {
        proposal: updated,
        launched: true,
        replayed: launchResult.replayed,
        launchOrigin: launchResult.launchOrigin,
        spawnId: launchResult.spawnId,
      };
    }

    const errorMessage = outcome.nextState === "launch_failed" ? outcome.error : "commander launch failed";
    const failed = (await this.deps.store.markLaunchFailed(
      approved.id,
      errorMessage,
      Math.floor(this.now()),
    )) ?? approved;
    await this.notifySettledBestEffort();
    await this.notifyStatusChangedBestEffort(failed);
    return {
      proposal: failed,
      launched: false,
      replayed: false,
      error: errorMessage,
    };
  }

  /**
   * 実行先に自己管理の拠点 (`site:<siteId>`) を選んだときの本社側処理 (段 8)。
   * - 未接続・持ち主不一致・失効・連合未設定は 409 (`LaunchProposalSiteTargetUnavailableError`) で断り、
   *   黙って本社 PC で動かさない。
   * - 本社側では券を一切作らず起動もせず、`site_pending` に遷移して `proposal-offer` だけを転送する。
   */
  private async executeSiteForward(
    id: string,
    siteId: string,
    normalized: ReturnType<typeof normalizeRunInput>,
  ): Promise<RunLaunchProposalOutcome> {
    if (!this.deps.siteTargetPort) {
      throw new LaunchProposalSiteTargetUnavailableError(siteId, "federation_unavailable");
    }
    const check = this.deps.siteTargetPort.checkSiteTarget(siteId);
    if (!check.ok) {
      throw new LaunchProposalSiteTargetUnavailableError(siteId, check.reason);
    }
    if (!this.deps.store.markSitePendingInTransaction) {
      throw new LaunchProposalSiteTargetUnavailableError(siteId, "store_unsupported");
    }
    const markSitePending = this.deps.store.markSitePendingInTransaction.bind(this.deps.store);
    const nowMs = normalized.nowMs ?? Math.floor(this.now());

    const decision = await this.deps.store.runInTransaction<
      { readonly kind: "replay"; readonly proposal: LaunchProposal }
      | { readonly kind: "forward"; readonly proposal: LaunchProposal }
    >(async (tx) => {
      const current = await this.deps.store.findById(id, tx);
      if (!current) {
        throw new LaunchProposalNotFoundError(id);
      }
      const transition = decideSiteProposalForward(current, siteId);
      if (transition.action === "replay") {
        return { kind: "replay", proposal: current };
      }
      if (transition.action === "conflict") {
        throw new LaunchProposalStateConflictError(id, transition.state);
      }

      const forwarded = await markSitePending(
        {
          id: current.id,
          fromStates: ["pending", "launch_failed"],
          stages: normalized.stages,
          commander: normalized.commander,
          target: normalized.target,
          targetSiteId: siteId,
          note: normalized.note,
          nowMs,
        },
        tx,
      );
      if (!forwarded) {
        const latest = await this.deps.store.findById(id, tx);
        if (!latest) throw new LaunchProposalNotFoundError(id);
        const latestTransition = decideSiteProposalForward(latest, siteId);
        if (latestTransition.action === "replay") {
          return { kind: "replay", proposal: latest };
        }
        throw new LaunchProposalStateConflictError(id, latest.state);
      }
      return { kind: "forward", proposal: forwarded };
    });

    if (decision.kind === "replay") {
      return {
        proposal: decision.proposal,
        launched: decision.proposal.state === "launched",
        forwarded: decision.proposal.state === "site_pending",
        ...(decision.proposal.target_site_id ? { targetSiteId: decision.proposal.target_site_id } : {}),
        replayed: true,
      };
    }

    const proposal = decision.proposal;
    const offer = buildProposalOfferFrame({
      hqProposalId: proposal.id,
      kind: proposal.kind,
      project: proposal.project,
      title: proposal.title,
      body: proposal.body,
      taskReference: proposal.task_reference,
      originRef: proposal.origin_ref,
      issuer: proposal.issuer,
      suggestedStages: proposal.selected_stages,
      suggestedCommander: proposal.selected_commander,
      note: proposal.run_note,
      expiresAt: proposal.expires_at,
    });

    const delivered = this.deps.siteTargetPort.sendProposalOffer(siteId, offer);
    if (!delivered) {
      const errorMessage = `failed to deliver proposal offer to site ${siteId}`;
      const failed = this.deps.store.markSiteForwardFailed
        ? (await this.deps.store.markSiteForwardFailed(proposal.id, errorMessage, Math.floor(this.now()))) ?? proposal
        : proposal;
      await this.notifySettledBestEffort();
      return {
        proposal: failed,
        launched: false,
        forwarded: false,
        targetSiteId: siteId,
        replayed: false,
        error: errorMessage,
      };
    }

    await this.notifySettledBestEffort();
    return {
      proposal,
      launched: false,
      forwarded: true,
      targetSiteId: siteId,
      replayed: false,
    };
  }

  async dismiss(id: string, rawReason?: unknown, nowMs?: number): Promise<LaunchProposal> {
    const reason = normalizeDismissReason(rawReason);
    const ts = nowMs !== undefined ? Math.floor(nowMs) : Math.floor(this.now());
    const dismissed = await this.deps.store.dismiss(id, reason, ts);
    if (!dismissed) {
      const existing = await this.deps.store.findById(id);
      if (!existing) throw new LaunchProposalNotFoundError(id);
      throw new LaunchProposalStateConflictError(id, existing.state);
    }
    await this.notifySettledBestEffort();
    await this.notifyStatusChangedBestEffort(dismissed);
    return dismissed;
  }

  async expirePending(nowMs?: number): Promise<number> {
    const ts = nowMs !== undefined ? Math.floor(nowMs) : Math.floor(this.now());
    if (this.deps.store.expirePendingAndReturn) {
      const expired = await this.deps.store.expirePendingAndReturn(ts);
      if (expired.length > 0) {
        await this.notifySettledBestEffort();
        for (const proposal of expired) {
          await this.notifyStatusChangedBestEffort(proposal);
        }
      }
      return expired.length;
    }
    const count = await this.deps.store.expirePending(ts);
    if (count > 0) {
      await this.notifySettledBestEffort();
    }
    return count;
  }

  async recordLaunchedSession(id: string, sessionId: string, nowMs?: number): Promise<LaunchProposal | null> {
    const trimmedSessionId = sessionId.trim();
    if (!id.trim() || !trimmedSessionId) return null;
    const ts = nowMs !== undefined ? Math.floor(nowMs) : Math.floor(this.now());
    return this.deps.store.recordLaunchedSession(id.trim(), trimmedSessionId, ts);
  }

  private async notifySettledBestEffort(): Promise<void> {
    if (!this.deps.onProposalSettled) return;
    try {
      await this.deps.onProposalSettled();
    } catch {
      // カード同期失敗で承認・起動の事実を取り消さない (CC-NODE-07)。
    }
  }

  private async notifyStatusChangedBestEffort(proposal: LaunchProposal): Promise<void> {
    if (!proposal.hq_proposal_id || !this.deps.onProposalStatusChanged) return;
    try {
      await this.deps.onProposalStatusChanged(proposal);
    } catch {
      // 本社への状態返送失敗で拠点側の承認・起動の事実を取り消さない (CC-NODE-07)。
    }
  }
}
