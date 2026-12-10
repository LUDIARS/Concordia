/**
 * Colab の実行の台帳の期限の消去と人単位の書き出し・削除 (spec/data/log-retention.md §8.4)。
 *
 * 本文は持たない (結果は数値・digest・名前)。 依頼者の ID (binding の `ownerId`、 `owner_scope` はその指紋) を持つ。
 * 消してよいのは解放した行 (`active = 0`、 `resourceRelease === "released"`) だけ。 動いている行は期限でも
 * 人単位の削除でも触らない (lease と同時に 1 件の決まりが正しさに関わる)。
 *
 * SRP: 期限と人単位の SQL だけ。 期間は src/retention/side-store-retention.ts。
 */

import { dialectOf, type SqlDialect } from "../db/port/dialect.js";
import type { DbPort } from "../db/port/types.js";

function released(d: SqlDialect): string {
  return `active = 0 AND released_at IS NOT NULL AND ${d.jsonText("payload", "$.resourceRelease")} = 'released'`;
}

function ownerOf(d: SqlDialect): string {
  return d.jsonText("payload", "$.binding.ownerId");
}

export const REDACTED_COLAB_OWNER = "redacted";

export interface ColabRunExport {
  attempt_id: string;
  task_reference: string;
  target_id: string;
  organization_id: string;
  created_at: number;
  released_at: number | null;
  active: boolean;
}

export class ColabJournalRetentionRepo {
  constructor(private readonly db: DbPort) {}

  async deleteReleasedBefore(cutoffMs: number, limit: number): Promise<number> {
    return (await this.db.exec(
      `DELETE FROM runs WHERE id IN (SELECT id FROM runs WHERE ${released(dialectOf(this.db))} AND released_at < ? LIMIT ?)`, [cutoffMs, limit])).changes;
  }

  async exportOwner(userId: string): Promise<ColabRunExport[]> {
    const rows = await this.db.query<{ payload: string; created_at: number; released_at: number | null; active: number }>(
      `SELECT payload, created_at, released_at, active FROM runs WHERE ${ownerOf(dialectOf(this.db))} = ? ORDER BY created_at`,
      [userId]);
    return rows.map((row) => {
      const run = JSON.parse(row.payload) as { attemptId: string; taskReference: string; targetId: string; binding: { organizationId: string } };
      return {
        attempt_id: run.attemptId, task_reference: run.taskReference, target_id: run.targetId,
        organization_id: run.binding.organizationId, created_at: Number(row.created_at),
        released_at: row.released_at === null ? null : Number(row.released_at), active: Number(row.active) === 1,
      };
    });
  }

  /** 解放した行の依頼者を落とす。 動いている行は残し、 その数を返す。 */
  async eraseOwner(userId: string): Promise<{ erased: number; kept: number }> {
    const d = dialectOf(this.db);
    const redacted = d.jsonSet("payload", [{ path: "$.binding.ownerId", value: "?", type: "text" }]);
    const erased = (await this.db.exec(
      `UPDATE runs SET payload = ${redacted}, owner_scope = CAST(? AS text) || id
        WHERE ${released(d)} AND ${ownerOf(d)} = ?`,
      [REDACTED_COLAB_OWNER, `${REDACTED_COLAB_OWNER}:`, userId])).changes;
    const kept = await this.db.query<{ total: number }>(
      `SELECT count(*) AS total FROM runs WHERE NOT (${released(d)}) AND ${ownerOf(d)} = ?`, [userId]);
    return { erased, kept: Number(kept[0]?.total ?? 0) };
  }
}
