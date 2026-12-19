/**
 * 本人の券 (owner_tickets) の永続リポジトリ。
 *
 * - DbQueryable / inWriteTransaction を使用し、呼び出し側が開いた DbTransaction を渡された場合は
 *   そのトランザクションの中で動く (段 2 の提案承認と同一トランザクションで呼べる)。
 * - 同一 (proposal_id, request_id) の再送・同時実行でも券は 1 枚だけ (ON CONFLICT DO NOTHING + SELECT)。
 * - DB 読み書き失敗時はすべて OwnerTicketUnavailableError (owner_ticket_unavailable) を投げ、黙って素通ししない。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { randomUUID } from "node:crypto";
import { clampListLimit, clampListOffset } from "./list-limit.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable, DbTransaction } from "./port/types.js";
import { inWriteTransaction } from "./port/write-transaction.js";
import {
  OWNER_TICKET_ID_PREFIX,
  OwnerTicketUnavailableError,
  type ListOwnerTicketsOptions,
  type NormalizedIssueOwnerTicketInput,
  type OwnerTicket,
  type OwnerTicketEvidence,
  type OwnerTicketIssuedVia,
} from "../personal-contract/owner-ticket.js";

interface OwnerTicketRow {
  id: string;
  issued_at: number | string;
  issued_via: OwnerTicketIssuedVia;
  evidence: OwnerTicketEvidence;
  issued_by: string;
  proposal_id: string;
  request_id: string;
  project: string | null;
  consumed_at: number | string;
  launched_session_id: string | null;
}

const SELECT_COLUMNS = `id, issued_at, issued_via, evidence, issued_by, proposal_id, request_id, project, consumed_at, launched_session_id`;

function toOwnerTicket(row: OwnerTicketRow): OwnerTicket {
  return {
    id: row.id,
    issued_at: Number(row.issued_at),
    issued_via: row.issued_via,
    evidence: row.evidence,
    issued_by: row.issued_by,
    proposal_id: row.proposal_id,
    request_id: row.request_id,
    project: row.project,
    consumed_at: Number(row.consumed_at),
    launched_session_id: row.launched_session_id,
  };
}

function wrapUnavailable(operation: string, err: unknown): never {
  if (err instanceof OwnerTicketUnavailableError) throw err;
  throw new OwnerTicketUnavailableError(`owner_tickets ${operation} failed`, { cause: err });
}

export interface IssueAndConsumeResult {
  readonly ticket: OwnerTicket;
  readonly created: boolean;
}

export interface OwnerTicketsRepoOptions {
  readonly generateId?: () => string;
  readonly now?: () => number;
}

export class OwnerTicketsRepo {
  private readonly generateId: () => string;
  private readonly now: () => number;

  constructor(private readonly db: DbQueryable, options: OwnerTicketsRepoOptions = {}) {
    this.generateId = options.generateId ?? (() => `${OWNER_TICKET_ID_PREFIX}${randomUUID()}`);
    this.now = options.now ?? Date.now;
  }

  /**
   * 券を発行しつつ使用済みにする。同一 (proposal_id, request_id) の再送・同時実行でも 1 枚だけ。
   * 呼び出し側の DbTransaction を渡された場合はそのトランザクション内で実行する。
   */
  async issueAndConsume(
    input: NormalizedIssueOwnerTicketInput,
    tx?: DbTransaction,
  ): Promise<IssueAndConsumeResult> {
    const target = tx ?? this.db;
    const id = this.generateId();
    const ts = Math.floor(input.nowMs ?? this.now());
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        const inserted = await writeTx.exec(
          `INSERT INTO owner_tickets (
            id, issued_at, issued_via, evidence, issued_by,
            proposal_id, request_id, project, consumed_at, launched_session_id
          ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, NULL)
          ON CONFLICT (proposal_id, request_id) DO NOTHING`,
          [
            id,
            ts,
            input.issuedVia,
            input.evidence,
            input.issuedBy,
            input.proposalId,
            input.requestId,
            input.project,
            ts,
          ],
        );
        const row = await queryOne<OwnerTicketRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM owner_tickets WHERE proposal_id = ? AND request_id = ?`,
          [input.proposalId, input.requestId],
        );
        if (!row) {
          throw new OwnerTicketUnavailableError("owner_tickets row missing after upsert");
        }
        return {
          ticket: toOwnerTicket(row),
          created: inserted.changes === 1,
        };
      });
    } catch (err) {
      wrapUnavailable("issueAndConsume", err);
    }
  }

  async findById(id: string, tx?: DbQueryable): Promise<OwnerTicket | null> {
    const target = tx ?? this.db;
    try {
      const row = await queryOne<OwnerTicketRow>(
        target,
        `SELECT ${SELECT_COLUMNS} FROM owner_tickets WHERE id = ?`,
        [id],
      );
      return row ? toOwnerTicket(row) : null;
    } catch (err) {
      wrapUnavailable("findById", err);
    }
  }

  async findByProposalRequest(
    proposalId: string,
    requestId: string,
    tx?: DbQueryable,
  ): Promise<OwnerTicket | null> {
    const target = tx ?? this.db;
    try {
      const row = await queryOne<OwnerTicketRow>(
        target,
        `SELECT ${SELECT_COLUMNS} FROM owner_tickets WHERE proposal_id = ? AND request_id = ?`,
        [proposalId, requestId],
      );
      return row ? toOwnerTicket(row) : null;
    } catch (err) {
      wrapUnavailable("findByProposalRequest", err);
    }
  }

  /**
   * 券で起動したセッション ID を記録する (最初の 1 回だけ保存し、上書きしない)。
   */
  async recordLaunchedSession(
    ticketId: string,
    sessionId: string,
    tx?: DbQueryable,
  ): Promise<OwnerTicket | null> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        await writeTx.exec(
          `UPDATE owner_tickets SET launched_session_id = ? WHERE id = ? AND launched_session_id IS NULL`,
          [sessionId, ticketId],
        );
        const row = await queryOne<OwnerTicketRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM owner_tickets WHERE id = ?`,
          [ticketId],
        );
        return row ? toOwnerTicket(row) : null;
      });
    } catch (err) {
      wrapUnavailable("recordLaunchedSession", err);
    }
  }

  /** 監査用の一覧。新しい順 (issued_at DESC, id DESC) で SQLite / Postgres 両対応。 */
  async list(options: ListOwnerTicketsOptions = {}): Promise<OwnerTicket[]> {
    const limit = clampListLimit(options.limit);
    const offset = clampListOffset(options.offset);
    const proposalId = options.proposalId?.trim() || null;
    try {
      const rows = proposalId
        ? await this.db.query<OwnerTicketRow>(
          `SELECT ${SELECT_COLUMNS} FROM owner_tickets
           WHERE proposal_id = ?
           ORDER BY issued_at DESC, id DESC
           LIMIT ? OFFSET ?`,
          [proposalId, limit, offset],
        )
        : await this.db.query<OwnerTicketRow>(
          `SELECT ${SELECT_COLUMNS} FROM owner_tickets
           ORDER BY issued_at DESC, id DESC
           LIMIT ? OFFSET ?`,
          [limit, offset],
        );
      return rows.map(toOwnerTicket);
    } catch (err) {
      wrapUnavailable("list", err);
    }
  }
}
