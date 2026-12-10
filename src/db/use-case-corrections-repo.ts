/**
 * 人の訂正 (use_case_corrections) の repository。 会社 (subsidiary_id) ごとに分けて
 * 保存し、 起動時の読み出しも会社で絞る (CC-DLG-INV-01)。
 *
 * @implements spec/feature/dialogue-context.md §4 / §6
 * @implements SPEC-DLG-CORRECTIONS
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable, DbValue } from "./port/types.js";
import { queryOne, inWriteTransaction } from "./port/db-port.js";

export type CorrectionSource = "discord" | "webui" | "api";

export interface CorrectionRow {
  id: string;
  use_case_id: string;
  subsidiary_id: string | null;
  department_id: string | null;
  session_id: string | null;
  source: CorrectionSource;
  question: string;
  correction: string;
  author: string;
  active: number;
  created_at: number;
  updated_at: number;
}

export interface CorrectionCreateInput {
  use_case_id: string;
  subsidiary_id: string | null;
  department_id: string | null;
  session_id: string | null;
  source: CorrectionSource;
  question: string;
  correction: string;
  author: string;
}

export interface CorrectionPatchInput {
  question?: string;
  correction?: string;
  active?: boolean;
}

export class UseCaseCorrectionsRepo {
  constructor(private readonly db: DbQueryable) {}

  async create(input: CorrectionCreateInput, now: number = Date.now()): Promise<CorrectionRow> {
    const id = `corr_${randomUUID().replace(/-/g, "")}`;
    await this.db.exec(`
      INSERT INTO use_case_corrections(id, use_case_id, subsidiary_id, department_id, session_id, source,
        question, correction, author, active, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 1, ?, ?)
    `, [id, input.use_case_id, input.subsidiary_id, input.department_id, input.session_id, input.source,
      input.question, input.correction, input.author, now, now]);
    return (await this.find(id))!;
  }

  async find(id: string): Promise<CorrectionRow | null> {
    return (await queryOne<CorrectionRow>(this.db, "SELECT * FROM use_case_corrections WHERE id = ?", [id])) ?? null;
  }

  /** 管理画面用。 subsidiaryId を渡すとその会社だけ、 undefined なら全会社。 */
  async list(useCaseId: string, options: { subsidiaryId?: string | null; includeInactive?: boolean } = {}): Promise<CorrectionRow[]> {
    const where = ["use_case_id = ?"];
    const args: DbValue[] = [useCaseId];
    if (options.subsidiaryId !== undefined) {
      where.push("subsidiary_id IS NOT DISTINCT FROM ?");
      args.push(options.subsidiaryId);
    }
    if (!options.includeInactive) where.push("active = 1");
    return await this.db.query<CorrectionRow>(`SELECT * FROM use_case_corrections WHERE ${where.join(" AND ")} ORDER BY created_at DESC, id DESC`, [...args]);
  }

  /** 起動時に渡す分: 同じ会社・有効・新しい順に最大 limit 件。 */
  async listForLaunch(useCaseId: string, subsidiaryId: string | null, limit: number): Promise<CorrectionRow[]> {
    return await this.db.query<CorrectionRow>(`
      SELECT * FROM use_case_corrections
      WHERE use_case_id = ? AND subsidiary_id IS NOT DISTINCT FROM ? AND active = 1
      ORDER BY created_at DESC, id DESC
      LIMIT ?
    `, [useCaseId, subsidiaryId, limit]);
  }

  async patch(id: string, input: CorrectionPatchInput, now: number = Date.now()): Promise<CorrectionRow | null> {
    return inWriteTransaction(this.db, async (tx) => {
      const repo = new UseCaseCorrectionsRepo(tx);
      const row = await repo.find(id);
      if (!row) return null;
      await tx.exec(`
        UPDATE use_case_corrections SET question = ?, correction = ?, active = ?, updated_at = ? WHERE id = ?
      `, [input.question ?? row.question,
        input.correction ?? row.correction,
        input.active === undefined ? row.active : (input.active ? 1 : 0),
        now,
        id]);
      return await repo.find(id);
    });
  }

  async delete(id: string): Promise<boolean> {
    return (await this.db.exec("DELETE FROM use_case_corrections WHERE id = ?", [id])).changes > 0;
  }
}
