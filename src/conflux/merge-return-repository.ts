import { inWriteTransaction, queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import type { MergeReturnTarget, MergeReturnDecision } from "./merge-return-policy.js";

export type MergeReturnStatus = MergeReturnDecision | "build_rejected";
export interface MergeReturnRecord extends MergeReturnTarget {
  observation_key: string;
  status: MergeReturnStatus;
  reason: string | null;
  build_key: string | null;
  instruction_id: string | null;
  observed_at: number;
}

/** "conflux": a Conflux build was queued; "agent": the agent builds it; null: nothing was dispatched. */
export function mergeReturnBuildMode(record: Pick<MergeReturnRecord, "status" | "build_key">): "conflux" | "agent" | null {
  if (record.status !== "queued") return null;
  return record.build_key ? "conflux" : "agent";
}

export class MergeReturnRepository {
  /** db: 口そのもの、 または呼ぶ側のトランザクション (MergeReturnService.observe)。 */
  constructor(private readonly db: DbQueryable) {}

  async find(observationKey: string): Promise<MergeReturnRecord | null> {
    return queryOne<MergeReturnRecord>(this.db, "SELECT * FROM merge_playtest_returns WHERE observation_key = ?", [observationKey]);
  }

  async syncEnabledProjects(codes: readonly string[], now: number): Promise<Map<string, number>> {
    return inWriteTransaction(this.db, async (tx) => {
      const rows = await tx.query<{ project_code: string; enabled_at: number }>(
        "SELECT project_code, enabled_at FROM merge_playtest_return_projects");
      const enabled = new Map(rows.map(({ project_code, enabled_at }) => [project_code, enabled_at]));
      const desired = new Set(codes);
      for (const code of [...enabled.keys()]) {
        if (desired.has(code)) continue;
        await tx.exec("DELETE FROM merge_playtest_return_projects WHERE project_code = ?", [code]);
        enabled.delete(code);
      }
      for (const code of desired) {
        if (enabled.has(code)) continue;
        await tx.exec("INSERT INTO merge_playtest_return_projects (project_code, enabled_at) VALUES (?, ?)", [code, now]);
        enabled.set(code, now);
      }
      return enabled;
    });
  }

  async wasQueued(target: MergeReturnTarget): Promise<boolean> {
    return (await queryOne(this.db, `SELECT 1 FROM merge_playtest_returns
      WHERE project_code = ? AND merge_commit_sha = ? AND status = 'queued'`, [target.project_code, target.merge_commit_sha])) !== null;
  }

  async insert(record: MergeReturnRecord): Promise<void> {
    await this.db.exec(`INSERT INTO merge_playtest_returns
      (project_code, merge_commit_sha, branch, observation_key, status, reason, build_key, instruction_id, observed_at)
      VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)`, [
      record.project_code, record.merge_commit_sha, record.branch, record.observation_key, record.status,
      record.reason, record.build_key, record.instruction_id, record.observed_at,
    ]);
  }

  /**
   * プロジェクトの最後の受付記録と、最後の queued の記録 (Gen5 の流れの状態が読む、
   * spec/feature/gen5-flow-status.md CC-GEN5-STATUS-01)。
   */
  async latestForProject(projectCode: string): Promise<{ any: MergeReturnRecord | null; queued: MergeReturnRecord | null }> {
    const any = await queryOne<MergeReturnRecord>(this.db,
      "SELECT * FROM merge_playtest_returns WHERE project_code = ? ORDER BY id DESC LIMIT 1", [projectCode]);
    const queued = await queryOne<MergeReturnRecord>(this.db,
      "SELECT * FROM merge_playtest_returns WHERE project_code = ? AND status = 'queued' ORDER BY id DESC LIMIT 1", [projectCode]);
    return { any, queued };
  }

  async recent(): Promise<MergeReturnRecord[]> {
    return this.db.query<MergeReturnRecord>("SELECT * FROM merge_playtest_returns ORDER BY id DESC LIMIT 100");
  }
}
