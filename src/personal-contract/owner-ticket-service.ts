/**
 * 本人の券 (owner_tickets) のユースケース。
 *
 * - issueAndConsume(input, tx?): 入力を検証し、1 トランザクション内で券の発行かつ使用済み化を行う。
 * - launchWithTicket(ticketId, launch): DB から券を検証し、初回のみ起点 `self` で起動関数を呼ぶ。
 *   使用済みの券 ID で 2 回目の起動 (逐次・同時・再起動後) をしようとしたら起動せず最初の結果を返す (replayed: true)。
 *   保存先を読めない・書けないときは owner_ticket_unavailable で断り、起動しない (CC-UL-INV-10)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import type { DbQueryable, DbTransaction } from "../db/port/types.js";
import type { IssueAndConsumeResult } from "../db/owner-tickets-repo.js";
import { resolveLaunchOrigin } from "./launch-actor.js";
import type { LaunchOrigin } from "./launch-origin.js";
import {
  isValidOwnerTicketId,
  normalizeIssueOwnerTicketInput,
  normalizeSessionId,
  OwnerTicketNotFoundError,
  type IssueOwnerTicketInput,
  type ListOwnerTicketsOptions,
  type NormalizedIssueOwnerTicketInput,
  type OwnerTicket,
} from "./owner-ticket.js";

/** OwnerTicketService が永続層へ要求する最小ポート。 */
export interface OwnerTicketsStore {
  issueAndConsume(input: NormalizedIssueOwnerTicketInput, tx?: DbTransaction): Promise<IssueAndConsumeResult>;
  findById(id: string, tx?: DbQueryable): Promise<OwnerTicket | null>;
  recordLaunchedSession(ticketId: string, sessionId: string, tx?: DbQueryable): Promise<OwnerTicket | null>;
  list(options?: ListOwnerTicketsOptions): Promise<OwnerTicket[]>;
}

export interface OwnerTicketLaunchContext {
  readonly ticket: OwnerTicket;
  readonly origin: LaunchOrigin;
}

export interface OwnerTicketLaunchCallbackResult<T = unknown> {
  readonly launchedSessionId?: string | null;
  readonly result?: T;
}

export type OwnerTicketLaunchFn<T = unknown> = (
  context: OwnerTicketLaunchContext,
) => Promise<OwnerTicketLaunchCallbackResult<T> | void> | OwnerTicketLaunchCallbackResult<T> | void;

export interface OwnerTicketLaunchOutcome<T = unknown> {
  readonly ticket: OwnerTicket;
  readonly origin: LaunchOrigin;
  readonly launchedSessionId: string | null;
  readonly result?: T;
  readonly replayed: boolean;
}

interface StoredLaunchOutcome {
  readonly ticket: OwnerTicket;
  readonly origin: LaunchOrigin;
  readonly launchedSessionId: string | null;
  readonly result?: unknown;
}

const MAX_REMEMBERED_LAUNCHES = 1_000;

export class OwnerTicketService {
  private readonly inFlight = new Map<string, Promise<StoredLaunchOutcome>>();
  private readonly completed = new Map<string, StoredLaunchOutcome>();

  constructor(private readonly store: OwnerTicketsStore) {}

  /** 入力を検証し、券を発行かつ使用済みにする。tx があれば呼び出し側のトランザクションに参加する。 */
  async issueAndConsume(input: IssueOwnerTicketInput, tx?: DbTransaction): Promise<IssueAndConsumeResult> {
    const normalized = normalizeIssueOwnerTicketInput(input);
    return this.store.issueAndConsume(normalized, tx);
  }

  async findById(ticketId: string, tx?: DbQueryable): Promise<OwnerTicket | null> {
    return this.store.findById(ticketId, tx);
  }

  /**
   * 券を使って 1 回だけ起動する。
   * - DB から券を検証する (DB 障害なら OwnerTicketUnavailableError で断る。存在しなければ OwnerTicketNotFoundError)。
   * - 逐次・同時・再起動後 (別サービスインスタンス) の 2 回目以降は launch を呼ばず最初の結果を返す (replayed: true)。
   * - 初回のみ resolveLaunchOrigin(..., ownerTicketId: ticket.id) で self を組み立てて launch を呼ぶ。
   */
  async launchWithTicket<T = unknown>(
    ticketId: string,
    launch: OwnerTicketLaunchFn<T>,
  ): Promise<OwnerTicketLaunchOutcome<T>> {
    if (!isValidOwnerTicketId(ticketId)) {
      throw new OwnerTicketNotFoundError(String(ticketId));
    }
    const ticket = await this.store.findById(ticketId);
    if (!ticket) {
      throw new OwnerTicketNotFoundError(ticketId);
    }

    const origin = resolveLaunchOrigin({
      federation: false,
      adminTokenVerified: false,
      actor: null,
      authority: undefined,
      ownerTicketId: ticket.id,
    });

    // ここから inFlight.set まで await を挟まないことで、同一券 ID の同時実行を 1 回に絞る。
    const active = this.inFlight.get(ticket.id);
    if (active) {
      const first = await active;
      return {
        ...first,
        replayed: true,
      } as OwnerTicketLaunchOutcome<T>;
    }

    const remembered = this.completed.get(ticket.id);
    if (remembered) {
      return {
        ...remembered,
        ticket,
        launchedSessionId: ticket.launched_session_id ?? remembered.launchedSessionId,
        replayed: true,
      } as OwnerTicketLaunchOutcome<T>;
    }

    if (ticket.launched_session_id !== null) {
      return {
        ticket,
        origin,
        launchedSessionId: ticket.launched_session_id,
        replayed: true,
      };
    }

    const execution = (async (): Promise<StoredLaunchOutcome> => {
      const launched = await launch({ ticket, origin });
      const sessionId = normalizeSessionId(launched?.launchedSessionId);
      let finalTicket = ticket;
      if (sessionId) {
        const updated = await this.store.recordLaunchedSession(ticket.id, sessionId);
        if (updated) finalTicket = updated;
      }
      const outcome: StoredLaunchOutcome = {
        ticket: finalTicket,
        origin,
        launchedSessionId: finalTicket.launched_session_id ?? sessionId,
        ...(launched && "result" in launched && launched.result !== undefined ? { result: launched.result } : {}),
      };
      this.rememberLaunch(ticket.id, outcome);
      return outcome;
    })();

    this.inFlight.set(ticket.id, execution);
    try {
      const outcome = await execution;
      return {
        ...outcome,
        replayed: false,
      } as OwnerTicketLaunchOutcome<T>;
    } finally {
      if (this.inFlight.get(ticket.id) === execution) {
        this.inFlight.delete(ticket.id);
      }
    }
  }

  async recordLaunchedSession(
    ticketId: string,
    sessionId: string,
    tx?: DbQueryable,
  ): Promise<OwnerTicket | null> {
    const normalizedSessionId = normalizeSessionId(sessionId);
    if (!isValidOwnerTicketId(ticketId) || !normalizedSessionId) {
      return null;
    }
    const updated = await this.store.recordLaunchedSession(ticketId, normalizedSessionId, tx);
    if (updated) {
      const existing = this.completed.get(ticketId);
      if (existing) {
        this.completed.set(ticketId, {
          ...existing,
          ticket: updated,
          launchedSessionId: updated.launched_session_id ?? existing.launchedSessionId,
        });
      }
    }
    return updated;
  }

  async list(options: ListOwnerTicketsOptions = {}): Promise<OwnerTicket[]> {
    return this.store.list(options);
  }

  private rememberLaunch(ticketId: string, outcome: StoredLaunchOutcome): void {
    this.completed.set(ticketId, outcome);
    if (this.completed.size > MAX_REMEMBERED_LAUNCHES) {
      const oldestKey = this.completed.keys().next().value;
      if (oldestKey !== undefined) {
        this.completed.delete(oldestKey);
      }
    }
  }
}
