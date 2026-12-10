/**
 * AWS の実行の台帳の期限の消去と人単位の書き出し・削除 (spec/data/log-retention.md §8.3)。
 *
 * 消してよいのは解放を確かめた行 (`active = 0`、 投入を断られたか Excubitor の解放が confirmed / not_allocated) だけ。
 * 未解放・未確認の行を消すと二重の投入や枠の取り違えになるので、 期限でも人単位の削除でも触らない
 * (spec/feature/cloud-work-aws.md)。
 *
 * | 対象 | 消し方 | 期間 |
 * | --- | --- | --- |
 * | 実行の引数 (`inputs`) | 空にする | 解放から 30 日 (いまの行は引数を持たない。 持たせたときの守り) |
 * | 解放を確かめた行 | 消す | 解放から 180 日 |
 * | 提案 (`aws_proposals`、 引数を含む) | 消す | 期限 (15 分) |
 *
 * 依頼者は Cernere の user ID (`owner.userId`) で引く。
 *
 * SRP: 期限と人単位の SQL だけ。 期間は src/retention/side-store-retention.ts。
 */

import { dialectOf, type SqlDialect } from "../db/port/dialect.js";
import type { DbPort } from "../db/port/types.js";

/** 解放を確かめた行の条件 (active と payload の両方で確かめる)。 */
function released(d: SqlDialect): string {
  return `active = 0 AND released_at IS NOT NULL
  AND (${d.jsonText("payload", "$.refusal")} IS NOT NULL OR ${d.jsonText("payload", "$.job.release")} IN ('confirmed', 'not_allocated'))`;
}

function ownerOf(d: SqlDialect): string {
  return d.jsonText("payload", "$.owner.userId");
}

export const REDACTED_OWNER = "redacted";

export interface AwsRunExport {
  attempt_id: string;
  task_reference: string;
  target_id: string;
  session_id: string;
  organization_id: string;
  created_at: number;
  released_at: number | null;
  active: boolean;
}

export class AwsJournalRetentionRepo {
  constructor(private readonly db: DbPort) {}

  async clearInputsReleasedBefore(cutoffMs: number, limit: number): Promise<number> {
    const d = dialectOf(this.db);
    return (await this.db.exec(
      `UPDATE aws_runs SET payload = ${d.jsonRemove("payload", ["$.inputs", "$.request"])} WHERE id IN (
         SELECT id FROM aws_runs WHERE ${released(d)} AND released_at < ?
           AND (${d.jsonHas("payload", "$.inputs")} OR ${d.jsonHas("payload", "$.request")}) LIMIT ?)`,
      [cutoffMs, limit])).changes;
  }

  async deleteReleasedBefore(cutoffMs: number, limit: number): Promise<number> {
    return (await this.db.exec(
      `DELETE FROM aws_runs WHERE id IN (SELECT id FROM aws_runs WHERE ${released(dialectOf(this.db))} AND released_at < ? LIMIT ?)`,
      [cutoffMs, limit])).changes;
  }

  async deleteExpiredProposals(nowMs: number, limit: number): Promise<number> {
    return (await this.db.exec(
      `DELETE FROM aws_proposals WHERE id IN (SELECT id FROM aws_proposals WHERE expires_at <= ? LIMIT ?)`, [nowMs, limit])).changes;
  }

  async exportOwner(userId: string): Promise<AwsRunExport[]> {
    const rows = await this.db.query<{ payload: string; created_at: number; released_at: number | null; active: number }>(
      `SELECT payload, created_at, released_at, active FROM aws_runs WHERE ${ownerOf(dialectOf(this.db))} = ? ORDER BY created_at`,
      [userId]);
    return rows.map((row) => {
      const run = JSON.parse(row.payload) as {
        attemptId: string; taskReference: string; targetId: string; sessionId: string; owner: { organizationId: string };
      };
      return {
        attempt_id: run.attemptId, task_reference: run.taskReference, target_id: run.targetId, session_id: run.sessionId,
        organization_id: run.owner.organizationId, created_at: Number(row.created_at),
        released_at: row.released_at === null ? null : Number(row.released_at), active: Number(row.active) === 1,
      };
    });
  }

  /** 解放を確かめた行の依頼者を落とす。 動いている行は残し、 その数を返す (解放の後の掃除か、 もう一度の削除で消える)。 */
  async eraseOwner(userId: string): Promise<{ erased: number; kept: number }> {
    const d = dialectOf(this.db);
    const redacted = d.jsonSet("payload", [
      { path: "$.owner.userId", value: "?", type: "text" }, { path: "$.sessionId", value: "?", type: "text" }]);
    const erased = (await this.db.exec(
      `UPDATE aws_runs SET payload = ${redacted}
        WHERE ${released(d)} AND ${ownerOf(d)} = ?`,
      [REDACTED_OWNER, REDACTED_OWNER, userId])).changes;
    const kept = await this.db.query<{ total: number }>(
      `SELECT count(*) AS total FROM aws_runs WHERE NOT (${released(d)}) AND ${ownerOf(d)} = ?`, [userId]);
    return { erased, kept: Number(kept[0]?.total ?? 0) };
  }
}
