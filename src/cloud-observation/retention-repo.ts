/**
 * 観測の保管庫の期限の消去 (spec/data/log-retention.md §8.1)。 掃除の 1 回で最大 `limit` 件 (run か画像) を扱い、
 * 扱った件数を返す (0 になるまで繰り返す。 src/retention/retention-sweep.ts)。 run ごとに短いトランザクションで書く。
 *
 * | 対象 | 消し方 | 起点 |
 * | --- | --- | --- |
 * | 要約・質問・回答・イベントの文・画像 | 空にする / 画像は行を消す | 最後の受信か回答 (`updated_at`) |
 * | 配達した画像 | 行を消す | 配達 (`delivered_at`) |
 * | run の行 (回答者の Discord ID を含む)・イベント・画像 | 行を消す | 最後の受信か回答 |
 *
 * SRP: 期限の消去の SQL だけ。 期間は src/retention/side-store-retention.ts。
 */

import { queryOne } from "../db/port/db-port.js";
import { dialectOf } from "../db/port/dialect.js";
import type { DbPort } from "../db/port/types.js";
import { clearObservationBodies } from "./redaction.js";
import type { ObservationState } from "./state.js";

interface RunKey { target: string; attempt: string }

export class ObservationRetentionRepo {
  constructor(private readonly db: DbPort) {}

  /** 最後の受信か回答が cutoff より前の run の本文を空にし、 画像を消す。 */
  async clearBodiesOlderThan(cutoffMs: number, limit: number, nowMs: number): Promise<number> {
    const runs = await this.db.query<RunKey>(
      `SELECT target, attempt FROM observation_runs WHERE body_cleared_at IS NULL AND updated_at < ?
        ORDER BY updated_at LIMIT ?`, [cutoffMs, limit]);
    let cleared = 0;
    for (const run of runs) {
      cleared += await this.db.transaction(async (tx) => {
        const row = await queryOne<{ state: string }>(tx,
          `SELECT state FROM observation_runs WHERE target = ? AND attempt = ? AND body_cleared_at IS NULL AND updated_at < ?`,
          [run.target, run.attempt, cutoffMs]);
        if (!row) return 0;
        const state = clearObservationBodies(JSON.parse(row.state) as ObservationState);
        const emptied = dialectOf(tx).jsonSet("event", [{ path: "$.message", value: "''", type: "text" }]);
        await tx.exec(`UPDATE observation_events SET event = ${emptied} WHERE target = ? AND attempt = ?`,
          [run.target, run.attempt]);
        await tx.exec(`DELETE FROM observation_previews WHERE target = ? AND attempt = ?`, [run.target, run.attempt]);
        await tx.exec(`UPDATE observation_runs SET state = ?, body_cleared_at = ? WHERE target = ? AND attempt = ?`,
          [JSON.stringify(state), nowMs, run.target, run.attempt]);
        return 1;
      }, { mode: "write" });
    }
    return cleared;
  }

  /** 配達から cutoff より前の画像を消す。 */
  async deleteDeliveredPreviewsOlderThan(cutoffMs: number, limit: number): Promise<number> {
    const result = await this.db.exec(
      `DELETE FROM observation_previews WHERE (target, attempt, id) IN (
         SELECT target, attempt, id FROM observation_previews WHERE delivered_at IS NOT NULL AND delivered_at < ? LIMIT ?)`,
      [cutoffMs, limit]);
    return result.changes;
  }

  /** 最後の受信か回答が cutoff より前の run を、 イベント・画像ごと消す。 */
  async deleteRunsOlderThan(cutoffMs: number, limit: number): Promise<number> {
    const runs = await this.db.query<RunKey>(
      `SELECT target, attempt FROM observation_runs WHERE updated_at < ? ORDER BY updated_at LIMIT ?`, [cutoffMs, limit]);
    let deleted = 0;
    for (const run of runs) {
      deleted += await this.db.transaction(async (tx) => {
        const removed = await tx.exec(`DELETE FROM observation_runs WHERE target = ? AND attempt = ? AND updated_at < ?`,
          [run.target, run.attempt, cutoffMs]);
        if (removed.changes === 0) return 0;
        await tx.exec(`DELETE FROM observation_events WHERE target = ? AND attempt = ?`, [run.target, run.attempt]);
        await tx.exec(`DELETE FROM observation_previews WHERE target = ? AND attempt = ?`, [run.target, run.attempt]);
        return 1;
      }, { mode: "write" });
    }
    return deleted;
  }

  /** run が残っているか (本体 DB の配達の対応を消すかの判断。 src/cloud-observation/delivery-map-repo.ts)。 */
  async hasRun(target: string, attempt: string): Promise<boolean> {
    return (await queryOne(this.db, "SELECT 1 AS present FROM observation_runs WHERE target = ? AND attempt = ?", [target, attempt])) !== null;
  }
}
