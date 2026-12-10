/**
 * 依頼者メモ (requester_profiles) の repository。 投稿ユーザーごとのローカルな前提を
 * 会社 × platform × user で 1 行持つ。 値をログへ出さない (CC-DLG-INV-04)。
 *
 * @implements spec/feature/dialogue-context.md §4 / §7
 * @implements SPEC-DLG-PROFILES
 */

import { randomUUID } from "node:crypto";
import type { DbQueryable } from "./port/types.js";
import { queryOne } from "./port/db-port.js";

export type RequesterPlatform = "discord" | "slack";

export interface RequesterProfileRow {
  id: string;
  subsidiary_id: string | null;
  platform: RequesterPlatform;
  platform_user_id: string;
  display_name: string;
  skill_level: string;
  /** 役職 (tech-consultation.md §3)。 技術レベルと並ぶ事前ヒアリングの既定値。 */
  role_title: string;
  activities: string;
  notes: string;
  created_at: number;
  updated_at: number;
}

export interface RequesterIdentity {
  subsidiary_id: string | null;
  platform: RequesterPlatform;
  platform_user_id: string;
}

export interface RequesterProfileFields {
  display_name?: string;
  skill_level?: string;
  role_title?: string;
  activities?: string;
  notes?: string;
}

export class RequesterProfilesRepo {
  constructor(private readonly db: DbQueryable) {}

  async list(subsidiaryId: string | null): Promise<RequesterProfileRow[]> {
    return await this.db.query<RequesterProfileRow>("SELECT * FROM requester_profiles WHERE subsidiary_id IS NOT DISTINCT FROM ? ORDER BY display_name, platform_user_id", [subsidiaryId]);
  }

  async find(identity: RequesterIdentity): Promise<RequesterProfileRow | null> {
    return (await queryOne<RequesterProfileRow>(this.db, `
      SELECT * FROM requester_profiles WHERE subsidiary_id IS NOT DISTINCT FROM ? AND platform = ? AND platform_user_id = ?
    `, [identity.subsidiary_id, identity.platform, identity.platform_user_id])) ?? null;
  }

  async findById(id: string): Promise<RequesterProfileRow | null> {
    return (await queryOne<RequesterProfileRow>(this.db, "SELECT * FROM requester_profiles WHERE id = ?", [id])) ?? null;
  }

  async upsert(identity: RequesterIdentity, fields: RequesterProfileFields, now: number = Date.now()): Promise<RequesterProfileRow> {
    const existing = await this.find(identity);
    if (!existing) {
      const id = `rp_${randomUUID().replace(/-/g, "")}`;
      await this.db.exec(`
        INSERT INTO requester_profiles(id, subsidiary_id, platform, platform_user_id, display_name, skill_level,
          role_title, activities, notes, created_at, updated_at)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      `, [id, identity.subsidiary_id, identity.platform, identity.platform_user_id,
        fields.display_name ?? "", fields.skill_level ?? "", fields.role_title ?? "", fields.activities ?? "",
        fields.notes ?? "", now, now]);
      return (await this.findById(id))!;
    }
    await this.db.exec(`
      UPDATE requester_profiles
      SET display_name = ?, skill_level = ?, role_title = ?, activities = ?, notes = ?, updated_at = ?
      WHERE id = ?
    `, [fields.display_name ?? existing.display_name,
      fields.skill_level ?? existing.skill_level,
      fields.role_title ?? existing.role_title,
      fields.activities ?? existing.activities,
      fields.notes ?? existing.notes,
      now,
      existing.id]);
    return (await this.findById(existing.id))!;
  }

  async delete(id: string): Promise<boolean> {
    return (await this.db.exec("DELETE FROM requester_profiles WHERE id = ?", [id])).changes > 0;
  }
}
