import { queryOne } from "./port/db-port.js";
/**
 * 子会社ごとの巡回チャットの既定値 (spec/plan/2026-10-15-patrol-subsidiary-rules-design.md §2)。
 * 行が無い子会社は全体の既定値を使う。 config の検証は patrol-config.ts の SubsidiaryPatrolDefaults が持つ。
 */

import type { DbQueryable } from "./port/types.js";

export interface SubsidiaryPatrolDefaultsRow {
  subsidiary_id: string;
  /** JSON (SubsidiaryPatrolDefaults)。 */
  config: string;
  updated_at: number;
  updated_by: string;
}

export class SubsidiaryPatrolDefaultsRepo {
  constructor(private readonly db: DbQueryable) {}

  async get(subsidiaryId: string): Promise<SubsidiaryPatrolDefaultsRow | null> {
    return (await queryOne<SubsidiaryPatrolDefaultsRow>(this.db, `SELECT * FROM subsidiary_patrol_defaults WHERE subsidiary_id = ?`, [subsidiaryId])) ?? null;
  }

  async set(subsidiaryId: string, configJson: string, actor: string, now: number): Promise<SubsidiaryPatrolDefaultsRow> {
    await this.db.exec(`INSERT INTO subsidiary_patrol_defaults(subsidiary_id, config, updated_at, updated_by) VALUES (?, ?, ?, ?)
         ON CONFLICT(subsidiary_id) DO UPDATE SET config = excluded.config, updated_at = excluded.updated_at, updated_by = excluded.updated_by`, [subsidiaryId, configJson, now, actor]);
    return (await this.get(subsidiaryId))!;
  }
}
