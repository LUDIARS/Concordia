/**
 * ユースケース (use_cases) の repository。 保存と照会だけを持つ。
 *
 * @implements spec/feature/dialogue-context.md §4
 * @implements SPEC-DLG-USE-CASES
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";
import type { UseCaseFormatKey, UseCaseWorkMode } from "../dialogue/formats.js";

export interface UseCaseRow {
  id: string;
  name: string;
  slug: string;
  format: UseCaseFormatKey;
  summary: string;
  work_mode: UseCaseWorkMode;
  pre_data: string;
  use_requester_profile: number;
  /** 事前ヒアリング (tech-consultation.md §3)。 1 = 回答前に 4 項目を揃える。 */
  intake_enabled: number;
  archived_at: number | null;
  created_at: number;
  updated_at: number;
}

export interface UseCaseWriteInput {
  name: string;
  slug: string;
  format: UseCaseFormatKey;
  summary: string;
  work_mode: UseCaseWorkMode;
  pre_data: string;
  use_requester_profile: boolean;
  intake_enabled: boolean;
}

export class UseCasesRepo {
  constructor(private readonly db: DbQueryable) {}

  async list(options: { includeArchived?: boolean } = {}): Promise<UseCaseRow[]> {
    const where = options.includeArchived ? "" : "WHERE archived_at IS NULL";
    return await this.db.query<UseCaseRow>(`SELECT * FROM use_cases ${where} ORDER BY name, id`);
  }

  async find(id: string): Promise<UseCaseRow | null> {
    return (await queryOne<UseCaseRow>(this.db, "SELECT * FROM use_cases WHERE id = ?", [id])) ?? null;
  }

  async findBySlug(slug: string): Promise<UseCaseRow | null> {
    return (await queryOne<UseCaseRow>(this.db, "SELECT * FROM use_cases WHERE slug = ?", [slug])) ?? null;
  }

  async create(input: UseCaseWriteInput, now: number = Date.now()): Promise<UseCaseRow> {
    const id = `uc_${randomUUID().replace(/-/g, "")}`;
    await this.db.exec(`
      INSERT INTO use_cases(id, name, slug, format, summary, work_mode, pre_data, use_requester_profile,
        intake_enabled, archived_at, created_at, updated_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, NULL, ?, ?)
    `, [id, input.name, input.slug, input.format, input.summary, input.work_mode, input.pre_data,
      input.use_requester_profile ? 1 : 0, input.intake_enabled ? 1 : 0, now, now]);
    return (await this.find(id))!;
  }

  async patch(id: string, input: Partial<UseCaseWriteInput>, now: number = Date.now()): Promise<UseCaseRow | null> {
    const row = await this.find(id);
    if (!row) return null;
    await this.db.exec(`
      UPDATE use_cases
      SET name = ?, slug = ?, format = ?, summary = ?, work_mode = ?, pre_data = ?, use_requester_profile = ?,
        intake_enabled = ?, updated_at = ?
      WHERE id = ?
    `, [input.name ?? row.name,
      input.slug ?? row.slug,
      input.format ?? row.format,
      input.summary ?? row.summary,
      input.work_mode ?? row.work_mode,
      input.pre_data ?? row.pre_data,
      input.use_requester_profile === undefined ? row.use_requester_profile : (input.use_requester_profile ? 1 : 0),
      input.intake_enabled === undefined ? row.intake_enabled : (input.intake_enabled ? 1 : 0),
      now,
      id]);
    return await this.find(id);
  }

  /** 廃止 / 復帰 (冪等)。 */
  async setArchived(id: string, archived: boolean, now: number = Date.now()): Promise<UseCaseRow | null> {
    const row = await this.find(id);
    if (!row) return null;
    if ((row.archived_at !== null) === archived) return row;
    await this.db.exec("UPDATE use_cases SET archived_at = ?, updated_at = ? WHERE id = ?", [archived ? now : null, now, id]);
    return await this.find(id);
  }

  /** 部署から参照されている数 (削除の可否判定用)。 */
  async countDepartmentReferences(id: string): Promise<number> {
    const row = await queryOne<{ n: number }>(this.db, "SELECT COUNT(*) AS n FROM departments WHERE use_case_id = ?", [id]);
    return row?.n ?? 0;
  }

  async delete(id: string): Promise<boolean> {
    return (await this.db.exec("DELETE FROM use_cases WHERE id = ?", [id])).changes > 0;
  }
}
