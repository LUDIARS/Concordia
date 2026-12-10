/**
 * cost budget の永続層 (cost_daily_usage / cost_log_seen)。
 *
 *  - cost_daily_usage: local 日ごとの累積消費トークン。 予算判定の母数。
 *  - cost_log_seen   : ログファイル単位の「最後に観測した累積トークン」。
 *                      再起動を跨いで delta の二重計上を防ぐ baseline。
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。
 */

import { queryOne } from "../db/port/db-port.js";
import type { DbPort, DbQueryable } from "../db/port/types.js";
import type { AgyBudgetObservation } from "./agy-recent-usage.js";

export class CostBudgetRepo {
  constructor(private readonly db: DbPort) {}

  /** Commit the agy row position and its charges together, even on concurrent ticks. */
  async recordAgyUsage(observation: AgyBudgetObservation, dateIso: string, now: number): Promise<void> {
    const key = "agy:" + observation.path;
    await this.db.transaction(async (tx) => {
      const last = await logLastTotal(tx, key);
      if (last !== null && last < observation.lastIndex) {
        const delta = observation.rows.reduce((sum, row) => row.index > last ? sum + row.total : sum, 0);
        await addDayTokens(tx, dateIso, delta, now);
      }
      await setLogLastTotal(tx, key, Math.max(last ?? 0, observation.lastIndex), now);
    });
  }

  /**
   * ログファイルの累積トークンを観測した。 初回 (baseline が無い) は baseline だけを記録し、 当日へは足さない
   * (起動直後に既存ログの全累積を「今日の消費」 と誤計上しないため)。 増えていれば差分を当日へ足して
   * baseline を進める。 読みと書きを 1 つのトランザクションに入れ、 重なった tick で二重に足さない。
   */
  async recordLogTotal(logPath: string, total: number, dateIso: string, now: number): Promise<void> {
    await this.db.transaction(async (tx) => {
      const last = await logLastTotal(tx, logPath);
      if (last === null) {
        await setLogLastTotal(tx, logPath, total, now);
        return;
      }
      const delta = total - last;
      if (delta > 0) {
        await addDayTokens(tx, dateIso, delta, now);
        await setLogLastTotal(tx, logPath, total, now);
      }
    });
  }

  /** 指定日 (local "YYYY-MM-DD") の累積消費トークン。 無ければ 0。 */
  async getDayTokens(dateIso: string): Promise<number> {
    const row = await queryOne<{ tokens: number }>(this.db, `SELECT tokens FROM cost_daily_usage WHERE date_iso = ?`, [dateIso]);
    return row?.tokens ?? 0;
  }

  /** 指定日に delta トークンを加算する (負値は無視)。 */
  async addDayTokens(dateIso: string, delta: number, now: number): Promise<void> {
    await addDayTokens(this.db, dateIso, delta, now);
  }

  /** ログファイルの最後に観測した累積トークン (無ければ null = 未観測)。 */
  async getLogLastTotal(logPath: string): Promise<number | null> {
    return logLastTotal(this.db, logPath);
  }

  /** ログファイルの観測累積を更新する。 */
  async setLogLastTotal(logPath: string, total: number, now: number): Promise<void> {
    await setLogLastTotal(this.db, logPath, total, now);
  }

  /** 古い cost_log_seen 行を掃除する (mtime 監視窓を超えたファイルの baseline は不要)。 */
  async pruneLogSeen(olderThan: number): Promise<void> {
    await this.db.exec(`DELETE FROM cost_log_seen WHERE updated_at < ?`, [olderThan]);
  }
}

async function logLastTotal(db: DbQueryable, logPath: string): Promise<number | null> {
  const row = await queryOne<{ last_total: number }>(db, `SELECT last_total FROM cost_log_seen WHERE log_path = ?`, [logPath]);
  return row?.last_total ?? null;
}

async function addDayTokens(db: DbQueryable, dateIso: string, delta: number, now: number): Promise<void> {
  if (!Number.isFinite(delta) || delta <= 0) return;
  await db.exec(
    `INSERT INTO cost_daily_usage(date_iso, tokens, updated_at) VALUES(?, ?, ?)
     ON CONFLICT(date_iso) DO UPDATE SET tokens = cost_daily_usage.tokens + excluded.tokens, updated_at = excluded.updated_at`,
    [dateIso, Math.floor(delta), now],
  );
}

async function setLogLastTotal(db: DbQueryable, logPath: string, total: number, now: number): Promise<void> {
  await db.exec(
    `INSERT INTO cost_log_seen(log_path, last_total, updated_at) VALUES(?, ?, ?)
     ON CONFLICT(log_path) DO UPDATE SET last_total = excluded.last_total, updated_at = excluded.updated_at`,
    [logPath, Math.floor(total), now],
  );
}
