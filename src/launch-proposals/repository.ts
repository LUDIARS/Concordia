/**
 * 起動の提案 (launch_proposals) の永続リポジトリ。
 *
 * - `DbQueryable` / `inWriteTransaction` を使い SQLite / Postgres 両対応。
 * - `source_key` 一意制約で同一出所の重複作成を防ぐ (`createOrFind`)。
 * - DB 読み書き失敗はすべて `LaunchProposalUnavailableError` (`launch_proposal_unavailable`) に変換し fail-closed で断る (CC-UL-INV-10)。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md
 */

import { randomUUID } from "node:crypto";
import { clampListLimit, clampListOffset } from "../db/list-limit.js";
import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable, DbTransaction, DbValue } from "../db/port/types.js";
import { inWriteTransaction } from "../db/port/write-transaction.js";
import {
  LAUNCH_PROPOSAL_ID_PREFIX,
  LaunchProposalUnavailableError,
  isLaunchCommander,
  isLaunchTarget,
  parseSelectedStagesJson,
  type LaunchCommander,
  type LaunchProposal,
  type LaunchProposalKind,
  type LaunchProposalState,
  type LaunchStage,
  type LaunchTarget,
  type ListLaunchProposalsOptions,
  type NormalizedCreateLaunchProposalInput,
} from "./proposal-domain.js";

interface LaunchProposalRow {
  id: string;
  kind: LaunchProposalKind;
  source_key: string;
  project: string | null;
  title: string;
  body: string;
  task_reference: string | null;
  preferred_target: string | null;
  origin_ref: string | null;
  issuer: string | null;
  state: LaunchProposalState;
  selected_stages_json: string | null;
  selected_commander: string | null;
  selected_target: string | null;
  run_note: string | null;
  ticket_id: string | null;
  launched_session_id: string | null;
  launch_error: string | null;
  dismiss_reason: string | null;
  target_site_id: string | null;
  site_proposal_id: string | null;
  hq_proposal_id: string | null;
  created_at: number | string;
  updated_at: number | string;
  expires_at: number | string;
}

const SELECT_COLUMNS = [
  "id",
  "kind",
  "source_key",
  "project",
  "title",
  "body",
  "task_reference",
  "preferred_target",
  "origin_ref",
  "issuer",
  "state",
  "selected_stages_json",
  "selected_commander",
  "selected_target",
  "run_note",
  "ticket_id",
  "launched_session_id",
  "launch_error",
  "dismiss_reason",
  "target_site_id",
  "site_proposal_id",
  "hq_proposal_id",
  "created_at",
  "updated_at",
  "expires_at",
].join(", ");

function toLaunchProposal(row: LaunchProposalRow): LaunchProposal {
  return {
    id: row.id,
    kind: row.kind,
    source_key: row.source_key,
    project: row.project,
    title: row.title,
    body: row.body,
    task_reference: row.task_reference,
    preferred_target: row.preferred_target,
    origin_ref: row.origin_ref,
    issuer: row.issuer,
    state: row.state,
    selected_stages: parseSelectedStagesJson(row.selected_stages_json),
    selected_commander: isLaunchCommander(row.selected_commander) ? row.selected_commander : null,
    selected_target: isLaunchTarget(row.selected_target) ? row.selected_target : null,
    run_note: row.run_note,
    ticket_id: row.ticket_id,
    launched_session_id: row.launched_session_id,
    launch_error: row.launch_error,
    dismiss_reason: row.dismiss_reason,
    target_site_id: row.target_site_id,
    site_proposal_id: row.site_proposal_id,
    hq_proposal_id: row.hq_proposal_id,
    created_at: Number(row.created_at),
    updated_at: Number(row.updated_at),
    expires_at: Number(row.expires_at),
  };
}

function wrapUnavailable(operation: string, err: unknown): never {
  if (err instanceof LaunchProposalUnavailableError) throw err;
  throw new LaunchProposalUnavailableError(`launch_proposals ${operation} failed`, { cause: err });
}

export interface CreateOrFindProposalResult {
  readonly proposal: LaunchProposal;
  readonly created: boolean;
}

export interface ApproveProposalInTxInput {
  readonly id: string;
  readonly fromStates: readonly LaunchProposalState[];
  readonly stages: readonly LaunchStage[];
  readonly commander: LaunchCommander;
  readonly target: LaunchTarget;
  readonly note: string | null;
  readonly ticketId: string;
  readonly nowMs: number;
}

export interface MarkSitePendingInTxInput {
  readonly id: string;
  readonly fromStates: readonly LaunchProposalState[];
  readonly stages: readonly LaunchStage[];
  readonly commander: LaunchCommander;
  readonly target: LaunchTarget;
  readonly targetSiteId: string;
  readonly note: string | null;
  readonly nowMs: number;
}

export interface ApplySiteStatusUpdateInput {
  readonly id: string;
  readonly targetSiteId: string;
  readonly expectedState: LaunchProposalState;
  readonly nextState: LaunchProposalState;
  readonly siteProposalId: string;
  readonly launchError: string | null;
  readonly dismissReason: string | null;
  readonly nowMs: number;
}

export interface LaunchProposalsRepoOptions {
  readonly generateId?: () => string;
}

export class LaunchProposalsRepository {
  private readonly generateId: () => string;

  constructor(
    private readonly db: DbQueryable,
    options: LaunchProposalsRepoOptions = {},
  ) {
    this.generateId = options.generateId ?? (() => `${LAUNCH_PROPOSAL_ID_PREFIX}${randomUUID()}`);
  }

  /** 呼び出し側のユースケースが書き込みトランザクション内で複数操作を原子的に組むための口。 */
  async runInTransaction<T>(fn: (tx: DbTransaction) => Promise<T>): Promise<T> {
    try {
      return await inWriteTransaction(this.db, (tx) => fn(tx as DbTransaction));
    } catch (err) {
      if (err instanceof Error && "code" in err && typeof (err as { code?: unknown }).code === "string") {
        throw err;
      }
      wrapUnavailable("runInTransaction", err);
    }
  }

  async createOrFind(
    input: NormalizedCreateLaunchProposalInput,
    tx?: DbTransaction,
  ): Promise<CreateOrFindProposalResult> {
    const target = tx ?? this.db;
    const id = this.generateId();
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        const inserted = await writeTx.exec(
          `INSERT INTO launch_proposals (
            id, kind, source_key, project, title, body,
            task_reference, preferred_target, origin_ref, issuer,
            state, selected_stages_json, selected_commander, selected_target,
            run_note, ticket_id, launched_session_id, launch_error, dismiss_reason,
            target_site_id, site_proposal_id, hq_proposal_id,
            created_at, updated_at, expires_at
          ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'pending', ?, ?, NULL, ?, NULL, NULL, NULL, NULL, NULL, NULL, ?, ?, ?, ?)
          ON CONFLICT (source_key) DO NOTHING`,
          [
            id,
            input.kind,
            input.sourceKey,
            input.project,
            input.title,
            input.body,
            input.taskReference,
            input.preferredTarget,
            input.originRef,
            input.issuer,
            input.suggestedStages ? JSON.stringify(input.suggestedStages) : null,
            input.suggestedCommander,
            input.initialNote,
            input.hqProposalId,
            input.nowMs,
            input.nowMs,
            input.expiresAt,
          ],
        );
        const row = await queryOne<LaunchProposalRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE source_key = ?`,
          [input.sourceKey],
        );
        if (!row) {
          throw new LaunchProposalUnavailableError("launch_proposals row missing after upsert");
        }
        return {
          proposal: toLaunchProposal(row),
          created: inserted.changes === 1,
        };
      });
    } catch (err) {
      wrapUnavailable("createOrFind", err);
    }
  }

  async findById(id: string, tx?: DbQueryable): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      const row = await queryOne<LaunchProposalRow>(
        target,
        `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
        [id],
      );
      return row ? toLaunchProposal(row) : null;
    } catch (err) {
      wrapUnavailable("findById", err);
    }
  }

  async findBySourceKey(sourceKey: string, tx?: DbQueryable): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      const row = await queryOne<LaunchProposalRow>(
        target,
        `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE source_key = ?`,
        [sourceKey],
      );
      return row ? toLaunchProposal(row) : null;
    } catch (err) {
      wrapUnavailable("findBySourceKey", err);
    }
  }

  async list(options: ListLaunchProposalsOptions = {}): Promise<LaunchProposal[]> {
    const limit = clampListLimit(options.limit);
    const offset = clampListOffset(options.offset);
    const clauses: string[] = [];
    const params: DbValue[] = [];
    if (options.state) {
      clauses.push("state = ?");
      params.push(options.state);
    }
    if (options.kind) {
      clauses.push("kind = ?");
      params.push(options.kind);
    }
    const where = clauses.length > 0 ? `WHERE ${clauses.join(" AND ")}` : "";
    try {
      const rows = await this.db.query<LaunchProposalRow>(
        `SELECT ${SELECT_COLUMNS} FROM launch_proposals ${where} ORDER BY created_at DESC, id DESC LIMIT ? OFFSET ?`,
        [...params, limit, offset],
      );
      return rows.map(toLaunchProposal);
    } catch (err) {
      wrapUnavailable("list", err);
    }
  }

  /** One snapshot of pending counts and a bounded set of summaries per kind. */
  async readMorningDigest(nowMs: number, perKindLimit: number) {
    try {
      const rows = await this.db.query<{ kind: LaunchProposalKind; title: string; total: number | string }>(
        `SELECT kind, title, total FROM (
           SELECT kind, title, COUNT(*) OVER (PARTITION BY kind) AS total,
                  ROW_NUMBER() OVER (PARTITION BY kind ORDER BY created_at DESC, id DESC) AS item_rank
             FROM launch_proposals WHERE state = 'pending' AND expires_at > ?
         ) AS ranked WHERE item_rank <= ? ORDER BY kind, item_rank`,
        [nowMs, perKindLimit],
      );
      const counts: Partial<Record<LaunchProposalKind, number>> = {};
      const proposals = rows.map(({ kind, title, total }) => {
        counts[kind] = Number(total);
        return { kind, title };
      });
      return { counts, proposals };
    } catch (err) {
      wrapUnavailable("readMorningDigest", err);
    }
  }

  /**
   * 呼び出し側のトランザクション内で工程・司令塔・実行先・メモ・券 ID を保存し `approved` へ遷移させる。
   * 許可された遷移元 (`fromStates`) でなければ更新せず null を返す (CAS)。
   */
  async approveInTransaction(
    input: ApproveProposalInTxInput,
    tx: DbTransaction,
  ): Promise<LaunchProposal | null> {
    if (input.fromStates.length === 0) return null;
    const placeholders = input.fromStates.map(() => "?").join(", ");
    try {
      const result = await tx.exec(
        `UPDATE launch_proposals
         SET state = 'approved',
             selected_stages_json = ?,
             selected_commander = ?,
             selected_target = ?,
             run_note = ?,
             ticket_id = ?,
             target_site_id = NULL,
             site_proposal_id = NULL,
             launch_error = NULL,
             updated_at = ?
         WHERE id = ? AND state IN (${placeholders})`,
        [
          JSON.stringify(input.stages),
          input.commander,
          input.target,
          input.note,
          input.ticketId,
          input.nowMs,
          input.id,
          ...input.fromStates,
        ],
      );
      if (result.changes === 0) return null;
      const row = await queryOne<LaunchProposalRow>(
        tx,
        `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
        [input.id],
      );
      return row ? toLaunchProposal(row) : null;
    } catch (err) {
      wrapUnavailable("approveInTransaction", err);
    }
  }

  /**
   * 呼び出し側のトランザクション内で本社提案を「拠点で承認待ち (`site_pending`)」へ遷移させる。
   * 本社側では券を作らない (`ticket_id = NULL`)。
   */
  async markSitePendingInTransaction(
    input: MarkSitePendingInTxInput,
    tx: DbTransaction,
  ): Promise<LaunchProposal | null> {
    if (input.fromStates.length === 0) return null;
    const placeholders = input.fromStates.map(() => "?").join(", ");
    try {
      const result = await tx.exec(
        `UPDATE launch_proposals
         SET state = 'site_pending',
             selected_stages_json = ?,
             selected_commander = ?,
             selected_target = ?,
             run_note = ?,
             target_site_id = ?,
             site_proposal_id = NULL,
             ticket_id = NULL,
             launched_session_id = NULL,
             launch_error = NULL,
             updated_at = ?
         WHERE id = ? AND state IN (${placeholders})`,
        [
          JSON.stringify(input.stages),
          input.commander,
          input.target,
          input.note,
          input.targetSiteId,
          input.nowMs,
          input.id,
          ...input.fromStates,
        ],
      );
      if (result.changes === 0) return null;
      const row = await queryOne<LaunchProposalRow>(
        tx,
        `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
        [input.id],
      );
      return row ? toLaunchProposal(row) : null;
    } catch (err) {
      wrapUnavailable("markSitePendingInTransaction", err);
    }
  }

  async markSiteForwardFailed(
    id: string,
    error: string,
    nowMs: number,
    tx?: DbQueryable,
  ): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        await writeTx.exec(
          `UPDATE launch_proposals
           SET state = 'launch_failed',
               launch_error = ?,
               updated_at = ?
           WHERE id = ? AND state = 'site_pending'`,
          [error, nowMs, id],
        );
        const row = await queryOne<LaunchProposalRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
          [id],
        );
        return row ? toLaunchProposal(row) : null;
      });
    } catch (err) {
      wrapUnavailable("markSiteForwardFailed", err);
    }
  }

  /**
   * 拠点からの状態返送を本社提案へ反映する。転送先拠点と現在状態が一致するときだけ更新し、本社の券は触らない。
   */
  async applySiteStatusUpdate(
    input: ApplySiteStatusUpdateInput,
    tx?: DbQueryable,
  ): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        const res = await writeTx.exec(
          `UPDATE launch_proposals
           SET state = ?,
               site_proposal_id = COALESCE(?, site_proposal_id),
               launch_error = ?,
               dismiss_reason = ?,
               updated_at = ?
           WHERE id = ? AND target_site_id = ? AND state = ?`,
          [
            input.nextState,
            input.siteProposalId,
            input.launchError,
            input.dismissReason,
            input.nowMs,
            input.id,
            input.targetSiteId,
            input.expectedState,
          ],
        );
        if (res.changes === 0) return null;
        const row = await queryOne<LaunchProposalRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
          [input.id],
        );
        return row ? toLaunchProposal(row) : null;
      });
    } catch (err) {
      wrapUnavailable("applySiteStatusUpdate", err);
    }
  }

  async markLaunched(
    id: string,
    launchedSessionId: string | null,
    nowMs: number,
    tx?: DbQueryable,
  ): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        await writeTx.exec(
          `UPDATE launch_proposals
           SET state = 'launched',
               launched_session_id = COALESCE(launched_session_id, ?),
               launch_error = NULL,
               updated_at = ?
           WHERE id = ? AND state IN ('approved', 'launched')`,
          [launchedSessionId, nowMs, id],
        );
        const row = await queryOne<LaunchProposalRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
          [id],
        );
        return row ? toLaunchProposal(row) : null;
      });
    } catch (err) {
      wrapUnavailable("markLaunched", err);
    }
  }

  async markLaunchFailed(
    id: string,
    error: string,
    nowMs: number,
    tx?: DbQueryable,
  ): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        await writeTx.exec(
          `UPDATE launch_proposals
           SET state = 'launch_failed',
               launch_error = ?,
               updated_at = ?
           WHERE id = ? AND state = 'approved'`,
          [error, nowMs, id],
        );
        const row = await queryOne<LaunchProposalRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
          [id],
        );
        return row ? toLaunchProposal(row) : null;
      });
    } catch (err) {
      wrapUnavailable("markLaunchFailed", err);
    }
  }

  async dismiss(
    id: string,
    reason: string | null,
    nowMs: number,
    tx?: DbQueryable,
  ): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        const res = await writeTx.exec(
          `UPDATE launch_proposals
           SET state = 'dismissed',
               dismiss_reason = ?,
               updated_at = ?
           WHERE id = ? AND state = 'pending'`,
          [reason, nowMs, id],
        );
        if (res.changes === 0) return null;
        const row = await queryOne<LaunchProposalRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
          [id],
        );
        return row ? toLaunchProposal(row) : null;
      });
    } catch (err) {
      wrapUnavailable("dismiss", err);
    }
  }

  async expirePendingAndReturn(nowMs: number, tx?: DbQueryable): Promise<LaunchProposal[]> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        const candidates = await writeTx.query<LaunchProposalRow>(
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE state = 'pending' AND expires_at <= ?`,
          [nowMs],
        );
        if (candidates.length === 0) return [];
        await writeTx.exec(
          `UPDATE launch_proposals
           SET state = 'expired',
               updated_at = ?
           WHERE state = 'pending' AND expires_at <= ?`,
          [nowMs, nowMs],
        );
        return candidates.map((row) => ({
          ...toLaunchProposal(row),
          state: "expired" as const,
          updated_at: nowMs,
        }));
      });
    } catch (err) {
      wrapUnavailable("expirePendingAndReturn", err);
    }
  }

  async expirePending(nowMs: number, tx?: DbQueryable): Promise<number> {
    const expired = await this.expirePendingAndReturn(nowMs, tx);
    return expired.length;
  }

  /**
   * Lictor からセッション登録が届いたときに `launched_session_id` を紐付ける (初回のみ書き込み)。
   */
  async recordLaunchedSession(
    id: string,
    sessionId: string,
    nowMs: number,
    tx?: DbQueryable,
  ): Promise<LaunchProposal | null> {
    const target = tx ?? this.db;
    try {
      return await inWriteTransaction(target, async (writeTx) => {
        await writeTx.exec(
          `UPDATE launch_proposals
           SET launched_session_id = ?,
               updated_at = ?
           WHERE id = ? AND launched_session_id IS NULL`,
          [sessionId, nowMs, id],
        );
        const row = await queryOne<LaunchProposalRow>(
          writeTx,
          `SELECT ${SELECT_COLUMNS} FROM launch_proposals WHERE id = ?`,
          [id],
        );
        return row ? toLaunchProposal(row) : null;
      });
    } catch (err) {
      wrapUnavailable("recordLaunchedSession", err);
    }
  }
}
