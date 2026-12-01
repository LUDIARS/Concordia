import type { NumberedMigration } from "./migrator.js";

/**
 * 依頼者メモに公開ページの URL と技術レベルの判定を持たせる (spec/feature/tech-consultation.md §3.2)。
 *
 * @implements SPEC-CONSULT-SKILL-SOURCE
 */
export const requesterSkillAssessmentMigration: NumberedMigration = {
  version: 171,
  name: "requester-skill-assessment",
  source: "requester_profiles public page URLs and three-level skill assessment v1",
  up(db) {
    const existing = new Set(
      (db.prepare("PRAGMA table_info(requester_profiles)").all() as Array<{ name: string }>).map((column) => column.name),
    );
    const columns: ReadonlyArray<readonly [string, string]> = [
      ["github_url", "TEXT NOT NULL DEFAULT ''"],
      ["portfolio_url", "TEXT NOT NULL DEFAULT ''"],
      ["assessed_level", "TEXT NOT NULL DEFAULT ''"],
      ["assessment_strengths", "TEXT NOT NULL DEFAULT ''"],
      ["assessment_concerns", "TEXT NOT NULL DEFAULT ''"],
      ["assessment_ai_assistance", "TEXT NOT NULL DEFAULT ''"],
      ["assessment_basis", "TEXT NOT NULL DEFAULT ''"],
      ["assessment_source", "TEXT NOT NULL DEFAULT ''"],
      ["assessed_at", "INTEGER"],
    ];
    for (const [name, definition] of columns) {
      if (!existing.has(name)) db.exec(`ALTER TABLE requester_profiles ADD COLUMN ${name} ${definition}`);
    }
  },
};
