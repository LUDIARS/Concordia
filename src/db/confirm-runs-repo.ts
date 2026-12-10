/**
 * 確認 (develop に入った変更をユーザが動作確認する) の台帳。
 *
 * spec/feature/develop-confirm-flow.md §4 が schema の正本。
 */

import type { DbQueryable } from "./port/types.js";
import { queryOne, inWriteTransaction } from "./port/db-port.js";
import { randomUUID } from "node:crypto";

export type ConfirmStatus = "pending" | "confirming" | "confirmed" | "rejected" | "failed";

/** 確認待ち / 確認中 (= まだ決着していない) 状態。 */
export const OPEN_CONFIRM_STATUSES: readonly ConfirmStatus[] = ["pending", "confirming"];

export interface ConfirmRunRow {
  id: string;
  repo_origin: string;
  repo_name: string;
  service_code: string | null;
  pr_number: number;
  pr_title: string;
  pr_url: string | null;
  develop_sha: string | null;
  start_approved_by: string | null;
  promotion_approved_by: string | null;
  status: ConfirmStatus;
  memoria_task_id: number | null;
  actio_task_ref?: string | null;
  error: string | null;
  created_at: number;
  updated_at: number;
}

export interface CreateConfirmRunInput {
  repo_origin: string;
  repo_name: string;
  service_code?: string | null;
  pr_number: number;
  pr_title?: string;
  pr_url?: string | null;
  develop_sha?: string | null;
}

export class ConfirmRunsRepo {
  constructor(private readonly db: DbQueryable) {}

  /**
   * PR 1 件ぶんの確認を作る。 既にあれば作らず既存を返す (reconcile は同じ merge を
   * 何度も観測するので冪等性が要る)。
   */
  async createIfAbsent(input: CreateConfirmRunInput): Promise<{ row: ConfirmRunRow; created: boolean }> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new ConfirmRunsRepo(tx);
      const existing = await repo.findByPr(input.repo_origin, input.pr_number);
      if (existing) return { row: existing, created: false };

      const id = randomUUID();
      const now = Date.now();
      await tx.exec(`
        INSERT INTO confirm_runs(
          id, repo_origin, repo_name, service_code, pr_number, pr_title, pr_url,
          develop_sha, status, memoria_task_id, error, created_at, updated_at
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, 'pending', NULL, NULL, ?, ?)
      `, [id,
        input.repo_origin,
        input.repo_name,
        input.service_code ?? null,
        input.pr_number,
        input.pr_title ?? "",
        input.pr_url ?? null,
        input.develop_sha ?? null,
        now,
        now]);
      return { row: (await repo.find(id))!, created: true };
    });
  }

  async find(id: string): Promise<ConfirmRunRow | null> {
    return (await queryOne<ConfirmRunRow>(this.db, `SELECT * FROM confirm_runs WHERE id = ?`, [id])) ?? null;
  }

  async findByPr(repoOrigin: string, prNumber: number): Promise<ConfirmRunRow | null> {
    return (await queryOne<ConfirmRunRow>(this.db, `SELECT * FROM confirm_runs WHERE repo_origin = ? AND pr_number = ?`, [repoOrigin, prNumber])) ?? null;
  }

  /** 未決着 (pending / confirming) の確認を古い順に返す。 */
  async listOpen(): Promise<ConfirmRunRow[]> {
    return await this.db.query<ConfirmRunRow>(`SELECT * FROM confirm_runs WHERE status IN ('pending', 'confirming') ORDER BY created_at ASC`);
  }

  /**
   * あるサービスの未決着の確認。 連続でマージすると 1 サービスに複数溜まるが、 develop HEAD には
   * 全部入っているので確認は 1 回で足りる (start/ok はまとめて状態遷移させる)。
   */
  async listOpenForService(serviceCode: string): Promise<ConfirmRunRow[]> {
    return await this.db.query<ConfirmRunRow>(`SELECT * FROM confirm_runs
        WHERE service_code = ? AND status IN ('pending', 'confirming')
        ORDER BY created_at ASC`, [serviceCode]);
  }

  async listRecent(limit = 100): Promise<ConfirmRunRow[]> {
    return await this.db.query<ConfirmRunRow>(`SELECT * FROM confirm_runs ORDER BY created_at DESC LIMIT ?`, [limit]);
  }

  async setStatus(id: string, status: ConfirmStatus, error?: string | null): Promise<ConfirmRunRow | null> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new ConfirmRunsRepo(tx);
      const row = await repo.find(id);
      if (!row) return null;
      await tx.exec(`UPDATE confirm_runs SET status = ?, error = ?, updated_at = ? WHERE id = ?`, [status, error !== undefined ? error : row.error, Date.now(), id]);
      return await repo.find(id);
    });
  }

  async setMemoriaTaskId(id: string, taskId: number | null): Promise<void> {
    await this.db.exec(`UPDATE confirm_runs SET memoria_task_id = ?, updated_at = ? WHERE id = ?`, [taskId, Date.now(), id]);
  }

  async setActioTaskReference(id: string, reference: string): Promise<void> {
    await this.db.exec("UPDATE confirm_runs SET actio_task_ref = ?, updated_at = ? WHERE id = ?", [reference, Date.now(), id]);
  }

  async setDevelopSha(id: string, sha: string | null): Promise<void> {
    await this.db.exec(`UPDATE confirm_runs SET develop_sha = ?, updated_at = ? WHERE id = ?`, [sha, Date.now(), id]);
  }

  async setStartApproval(id: string, principalId: string): Promise<void> {
    await this.db.exec(`UPDATE confirm_runs
          SET start_approved_by = ?, promotion_approved_by = NULL, updated_at = ?
        WHERE id = ?`, [principalId, Date.now(), id]);
  }

  async setPromotionApproval(id: string, principalId: string): Promise<void> {
    await this.db.exec(`UPDATE confirm_runs SET promotion_approved_by = ?, updated_at = ? WHERE id = ?`, [principalId, Date.now(), id]);
  }
}
