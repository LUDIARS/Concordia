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
import type { LaunchOrigin } from "../personal-contract/launch-origin.js";
import { buildCommanderLaunchPrompt } from "./commander-prompt.js";
import type { ProposalLaunchPort } from "./launch-port.js";
import {
  DEFAULT_PROPOSAL_EXPIRE_DAYS,
  LaunchProposalNotFoundError,
  LaunchProposalStateConflictError,
  classifyLaunchOutcome,
  decideProposalRunTransition,
  normalizeCreateProposalInput,
  normalizeDismissReason,
  normalizeExpireDays,
  normalizeRunInput,
  type CreateLaunchProposalInput,
  type LaunchProposal,
  type ListLaunchProposalsOptions,
  type NormalizedCreateLaunchProposalInput,
  type RunLaunchProposalInput,
} from "./proposal-domain.js";
import type {
  ApproveProposalInTxInput,
  CreateOrFindProposalResult,
} from "./repository.js";

/** LaunchProposalsService が永続層へ要求する最小ポート。 */
export interface LaunchProposalsStore {
  runInTransaction<T>(fn: (tx: DbTransaction) => Promise<T>): Promise<T>;
  createOrFind(input: NormalizedCreateLaunchProposalInput, tx?: DbTransaction): Promise<CreateOrFindProposalResult>;
  findById(id: string, tx?: DbQueryable): Promise<LaunchProposal | null>;
  findBySourceKey(sourceKey: string, tx?: DbQueryable): Promise<LaunchProposal | null>;
  list(options?: ListLaunchProposalsOptions): Promise<LaunchProposal[]>;
  approveInTransaction(input: ApproveProposalInTxInput, tx: DbTransaction): Promise<LaunchProposal | null>;
  markLaunched(id: string, launchedSessionId: string | null, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
  markLaunchFailed(id: string, error: string, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
  dismiss(id: string, reason: string | null, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
  expirePending(nowMs: number, tx?: DbQueryable): Promise<number>;
  recordLaunchedSession(id: string, sessionId: string, nowMs: number, tx?: DbQueryable): Promise<LaunchProposal | null>;
}

export interface RunLaunchProposalOutcome {
  readonly proposal: LaunchProposal;
  readonly launched: boolean;
  readonly replayed: boolean;
  readonly launchOrigin?: LaunchOrigin;
  readonly spawnId?: string;
  readonly error?: string;
}

export interface LaunchProposalsServiceOptions {
  readonly store: LaunchProposalsStore;
  readonly launchPort: ProposalLaunchPort;
  readonly now?: () => number;
  readonly expireDays?: () => number;
  readonly generateRetryRequestId?: () => string;
  /** 提案が pending を抜けたあとに管制カード側を同期するための任意フック。 */
  readonly onProposalSettled?: () => Promise<void> | void;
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
    return {
      proposal: failed,
      launched: false,
      replayed: false,
      error: errorMessage,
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
    return dismissed;
  }

  async expirePending(nowMs?: number): Promise<number> {
    const ts = nowMs !== undefined ? Math.floor(nowMs) : Math.floor(this.now());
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
}
