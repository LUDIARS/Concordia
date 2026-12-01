/**
 * 依頼者メモ (requester_profiles) の repository。 投稿ユーザーごとのローカルな前提を
 * 会社 × platform × user で 1 行持つ。 値をログへ出さない (CC-DLG-INV-04)。
 *
 * @implements spec/feature/dialogue-context.md §4 / §7
 * @implements SPEC-DLG-PROFILES
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */

import { randomUUID } from "node:crypto";
import type Database from "better-sqlite3";

export type RequesterPlatform = "discord" | "slack";

/** 技術レベル判定の由来。 空は判定なし。 */
export type AssessmentSource = "" | "public_code" | "portfolio" | "report";

/** 公開ページからの技術レベル判定 (tech-consultation.md §3.2)。 */
export interface RequesterAssessmentColumns {
  /** 初級 / 中級 / 上級。 空は判定なし、 または「判定しない」。 */
  assessed_level: string;
  assessment_strengths: string;
  assessment_concerns: string;
  /** AI の手助けの形跡。 級とは別に記録する。 */
  assessment_ai_assistance: string;
  assessment_basis: string;
  assessment_source: AssessmentSource;
}

export interface RequesterProfileRow extends RequesterAssessmentColumns {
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
  github_url: string;
  portfolio_url: string;
  /** 判定した時刻 (ms)。 null は未判定。 */
  assessed_at: number | null;
  created_at: number;
  updated_at: number;
}

export interface RequesterIdentity {
  subsidiary_id: string | null;
  platform: RequesterPlatform;
  platform_user_id: string;
}

export interface RequesterProfileFields extends Partial<RequesterAssessmentColumns> {
  display_name?: string;
  skill_level?: string;
  role_title?: string;
  activities?: string;
  notes?: string;
  github_url?: string;
  portfolio_url?: string;
}

const ASSESSMENT_COLUMNS = [
  "assessed_level", "assessment_strengths", "assessment_concerns", "assessment_ai_assistance", "assessment_basis",
  "assessment_source",
] as const;
const URL_COLUMNS = ["github_url", "portfolio_url"] as const;
const TEXT_COLUMNS = [
  "display_name", "skill_level", "role_title", "activities", "notes", ...URL_COLUMNS, ...ASSESSMENT_COLUMNS,
] as const;

export class RequesterProfilesRepo {
  constructor(private readonly db: Database.Database) {}

  list(subsidiaryId: string | null): RequesterProfileRow[] {
    return this.db.prepare(
      "SELECT * FROM requester_profiles WHERE subsidiary_id IS ? ORDER BY display_name, platform_user_id",
    ).all(subsidiaryId) as RequesterProfileRow[];
  }

  find(identity: RequesterIdentity): RequesterProfileRow | null {
    return (this.db.prepare(`
      SELECT * FROM requester_profiles WHERE subsidiary_id IS ? AND platform = ? AND platform_user_id = ?
    `).get(identity.subsidiary_id, identity.platform, identity.platform_user_id) as RequesterProfileRow | undefined) ?? null;
  }

  findById(id: string): RequesterProfileRow | null {
    return (this.db.prepare("SELECT * FROM requester_profiles WHERE id = ?").get(id) as RequesterProfileRow | undefined) ?? null;
  }

  /** 無ければ空のメモ行を作る。 既にあれば表示名だけ空欄のときに埋める (人の編集を上書きしない)。 */
  ensure(identity: RequesterIdentity, displayName: string, now: number = Date.now()): RequesterProfileRow {
    const existing = this.find(identity);
    if (existing) {
      if (!existing.display_name && displayName) {
        this.db.prepare("UPDATE requester_profiles SET display_name = ?, updated_at = ? WHERE id = ?")
          .run(displayName, now, existing.id);
        return this.findById(existing.id)!;
      }
      return existing;
    }
    return this.upsert(identity, { display_name: displayName }, now);
  }

  /**
   * 渡した項目だけを書き換える。 判定の項目を渡せば判定時刻を今にする (由来を空にすれば判定を消す)。 判定を渡さずに URL を替えると、
   * 古い判定は消す (§3.2)。 級のある判定に、 空だった URL を足すだけなら残す (レポート由来の判定を消さない)。
   */
  upsert(identity: RequesterIdentity, fields: RequesterProfileFields, now: number = Date.now()): RequesterProfileRow {
    const existing = this.find(identity);
    const values = Object.fromEntries(
      TEXT_COLUMNS.map((column) => [column, fields[column] ?? existing?.[column] ?? ""]),
    ) as Record<(typeof TEXT_COLUMNS)[number], string>;
    let assessedAt = existing?.assessed_at ?? null;
    if (fields.assessment_source === "") {
      for (const column of ASSESSMENT_COLUMNS) values[column] = "";
      assessedAt = null;
    } else if (ASSESSMENT_COLUMNS.some((column) => fields[column] !== undefined)) {
      assessedAt = now;
    } else if (existing && URL_COLUMNS.some((column) => fields[column] !== undefined && fields[column] !== existing[column]
      && (existing[column] !== "" || existing.assessed_level === ""))) {
      for (const column of ASSESSMENT_COLUMNS) values[column] = "";
      assessedAt = null;
    }
    if (!existing) {
      const id = `rp_${randomUUID().replace(/-/g, "")}`;
      this.db.prepare(`
        INSERT INTO requester_profiles(id, subsidiary_id, platform, platform_user_id,
          ${TEXT_COLUMNS.join(", ")}, assessed_at, created_at, updated_at)
        VALUES (?, ?, ?, ?, ${TEXT_COLUMNS.map(() => "?").join(", ")}, ?, ?, ?)
      `).run(
        id, identity.subsidiary_id, identity.platform, identity.platform_user_id,
        ...TEXT_COLUMNS.map((column) => values[column]), assessedAt, now, now,
      );
      return this.findById(id)!;
    }
    this.db.prepare(`
      UPDATE requester_profiles
      SET ${TEXT_COLUMNS.map((column) => `${column} = ?`).join(", ")}, assessed_at = ?, updated_at = ?
      WHERE id = ?
    `).run(...TEXT_COLUMNS.map((column) => values[column]), assessedAt, now, existing.id);
    return this.findById(existing.id)!;
  }

  delete(id: string): boolean {
    return this.db.prepare("DELETE FROM requester_profiles WHERE id = ?").run(id).changes > 0;
  }
}
