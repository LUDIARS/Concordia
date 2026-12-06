/**
 * 保存期間の掃除が最後に成功した時刻 (schema_meta の 1 行)。 再起動をまたいで「今夜はもう済んだか」
 * 「24 時間を超えて止まっていたか」を判定するために持つ (src/retention/sweep-schedule.ts)。
 *
 * SRP: schema_meta の該当キーの読み書きだけ。
 */

import type Database from "better-sqlite3";

const LAST_SUCCESS_KEY = "retention.last_success_at";

export class RetentionStateRepo {
  constructor(private readonly db: Database.Database) {}

  lastSuccessMs(): number | null {
    const row = this.db.prepare(`SELECT value FROM schema_meta WHERE key = ?`).get(LAST_SUCCESS_KEY) as { value: string } | undefined;
    const value = row ? Number(row.value) : NaN;
    return Number.isFinite(value) ? value : null;
  }

  recordSuccess(nowMs: number): void {
    this.db.prepare(
      `INSERT INTO schema_meta (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value`,
    ).run(LAST_SUCCESS_KEY, String(Math.floor(nowMs)));
  }
}
