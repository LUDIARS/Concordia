/**
 * 保存期間の掃除が最後に成功した時刻 (schema_meta の 1 行)。 再起動をまたいで「今夜はもう済んだか」
 * 「24 時間を超えて止まっていたか」を判定するために持つ (src/retention/sweep-schedule.ts)。
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。
 *
 * SRP: schema_meta の該当キーの読み書きだけ。
 */

import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

const LAST_SUCCESS_KEY = "retention.last_success_at";

export class RetentionStateRepo {
  constructor(private readonly db: DbQueryable) {}

  async lastSuccessMs(): Promise<number | null> {
    const row = await queryOne<{ value: string }>(this.db, `SELECT value FROM schema_meta WHERE key = ?`, [LAST_SUCCESS_KEY]);
    const value = row ? Number(row.value) : NaN;
    return Number.isFinite(value) ? value : null;
  }

  async recordSuccess(nowMs: number): Promise<void> {
    await this.db.exec(
      `INSERT INTO schema_meta (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value`,
      [LAST_SUCCESS_KEY, String(Math.floor(nowMs))],
    );
  }
}
