import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export interface SkillSnapshotRow {
  id: number;
  repo_origin: string | null;
  repo_path: string;
  skill_name: string;
  ts: number;
  content_hash: string;
  content: string;
  size_bytes: number;
  line_count: number;
  section_count: number;
  source: string;
  poison_score: number;
  poison_reasons: string;
  growth_score: number;
  growth_notes: string;
}

export class SkillsRepo {
  constructor(private readonly db: DbQueryable) {}

  async insert(input: {
    repo_origin: string | null;
    repo_path: string;
    skill_name: string;
    content: string;
    content_hash: string;
    size_bytes: number;
    line_count: number;
    section_count: number;
    source: string;
    poison_score: number;
    poison_reasons: string[];
    growth_score: number;
    growth_notes: string[];
  }): Promise<SkillSnapshotRow> {
    const ts = Math.floor(Date.now() / 1000);
    const rows = await this.db.query<SkillSnapshotRow>(`INSERT INTO skill_snapshots(
          repo_origin, repo_path, skill_name, ts, content_hash, content,
          size_bytes, line_count, section_count, source,
          poison_score, poison_reasons, growth_score, growth_notes
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) RETURNING *`, [
        input.repo_origin,
        input.repo_path,
        input.skill_name,
        ts,
        input.content_hash,
        input.content,
        input.size_bytes,
        input.line_count,
        input.section_count,
        input.source,
        input.poison_score,
        JSON.stringify(input.poison_reasons),
        input.growth_score,
        JSON.stringify(input.growth_notes),
    ]);
    return rows[0]!;
  }

  async find(id: number): Promise<SkillSnapshotRow | null> {
    return (
      (await queryOne<SkillSnapshotRow>(this.db, `SELECT * FROM skill_snapshots WHERE id = ?`, [id])) ??
      null
    );
  }

  /** 直近 snapshot. 同じ (repo_path, skill_name) で最新のもの. */
  async latest(repoPath: string, skillName: string): Promise<SkillSnapshotRow | null> {
    return (
      (await queryOne<SkillSnapshotRow>(this.db, `SELECT * FROM skill_snapshots WHERE repo_path = ? AND skill_name = ?
           ORDER BY ts DESC LIMIT 1`, [repoPath, skillName])) ?? null
    );
  }

  async history(repoPath: string, skillName: string, limit = 50): Promise<SkillSnapshotRow[]> {
    return await this.db.query<SkillSnapshotRow>(`SELECT * FROM skill_snapshots WHERE repo_path = ? AND skill_name = ?
         ORDER BY ts DESC LIMIT ?`, [repoPath, skillName, limit]);
  }

  /** 各 (repo_path, skill_name) の最新 snapshot 一覧 */
  async listLatest(): Promise<SkillSnapshotRow[]> {
    return await this.db.query<SkillSnapshotRow>(`SELECT s.* FROM skill_snapshots s
         INNER JOIN (
           SELECT repo_path, skill_name, MAX(ts) AS max_ts
           FROM skill_snapshots GROUP BY repo_path, skill_name
         ) latest
           ON s.repo_path = latest.repo_path
          AND s.skill_name = latest.skill_name
          AND s.ts = latest.max_ts
         ORDER BY s.ts DESC`);
  }
}
