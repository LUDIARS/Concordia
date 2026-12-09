/**
 * 本体の DB に持つ、 観測の配達の対応 (Discord の設定の key-value) の後始末 (spec/data/log-retention.md §8.1)。
 *
 * フォーラムのスレッドとの対応 (`cloud_observation_thread:<target>:<attempt>`)、 スレッドからの引き
 * (`cloud_observation_thread_index:<thread>`)、 質問の投稿との対応 (`cloud_observation_question:<thread>:<message>`) は
 * 観測の保管庫と同じトランザクションで書いていない (別の DB)。 観測の run が期限で消えた後に残った対応を消す
 * (run と同じ 180 日)。 run が残っているかは観測の保管庫に聞く。
 *
 * 写し (kv-config-table) を通さず表を直接書く。 各プロセスの写しは定期の読み直しで消える。 値が変わっていたら消さない。
 *
 * SRP: 対応の行を選んで消す SQL だけ。
 */

import type { DbQueryable } from "../db/port/types.js";

const KEY_PATTERNS = ["cloud_observation_thread:%", "cloud_observation_thread_index:%", "cloud_observation_question:%"] as const;

interface MapRow { key: string; value: string }

/** 対応の行が指す run。 読めない値は null (消さない)。 */
export function deliveryMapRun(row: MapRow): { target: string; attempt: string } | null {
  try {
    const value = JSON.parse(row.value) as { target?: unknown; attempt?: unknown };
    return typeof value.target === "string" && typeof value.attempt === "string" ? { target: value.target, attempt: value.attempt } : null;
  } catch {
    return null;
  }
}

export class CloudObservationDeliveryMapRepo {
  constructor(private readonly db: DbQueryable) {}

  /** run が消えた対応の行を最大 `limit` 件消す。 */
  async deleteOrphans(hasRun: (target: string, attempt: string) => Promise<boolean>, limit: number): Promise<number> {
    const rows = await this.db.query<MapRow>(
      `SELECT key, value FROM discord_config WHERE ${KEY_PATTERNS.map(() => "key LIKE ?").join(" OR ")} ORDER BY key`, [...KEY_PATTERNS]);
    const known = new Map<string, boolean>();
    let deleted = 0;
    for (const row of rows) {
      if (deleted >= limit) break;
      const run = deliveryMapRun(row);
      if (!run) continue;
      const id = `${run.target}\n${run.attempt}`;
      if (!known.has(id)) known.set(id, await hasRun(run.target, run.attempt));
      if (known.get(id)) continue;
      deleted += (await this.db.exec("DELETE FROM discord_config WHERE key = ? AND value = ?", [row.key, row.value])).changes;
    }
    return deleted;
  }
}
