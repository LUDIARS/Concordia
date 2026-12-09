/**
 * cost_usage_samples の永続層 — 10 分毎のセッション別使用量サンプル (時系列)。
 *
 * 各行 = ある時刻における 1 セッションの「現在のコンテキスト占有」 と「累積消費トークン」。
 * WebUI の /cost が時刻範囲で読み出し、 折れ線グラフ化する。 集計 (バケット化 / 系列分け) は
 * 読み出し側 (api/cost.ts) で行い、 ここは insert と範囲取得だけを持つ (SRP)。
 *
 * DB は非同期の口越しに触る (spec/design/db-port.md)。
 */

import type { DbPort } from "./port/types.js";

export interface CostUsageSampleInput {
  ts: number;
  session_id: string;
  subsidiary_id: string | null;
  provider: string | null;
  context_tokens: number | null;
  cost_tokens: number;
}

export interface CostUsageSampleRow extends CostUsageSampleInput {
  id: number;
}

const INSERT_SQL = `INSERT INTO cost_usage_samples
  (ts, session_id, subsidiary_id, provider, context_tokens, cost_tokens)
VALUES (?, ?, ?, ?, ?, ?)`;

function insertParams(s: CostUsageSampleInput): Array<string | number | null> {
  return [
    Math.floor(s.ts),
    s.session_id,
    s.subsidiary_id,
    s.provider,
    s.context_tokens === null ? null : Math.floor(s.context_tokens),
    Math.floor(s.cost_tokens),
  ];
}

export class CostUsageSamplesRepo {
  constructor(private readonly db: DbPort) {}

  /** 1 サンプルを記録する。 */
  async insert(s: CostUsageSampleInput): Promise<void> {
    await this.db.exec(INSERT_SQL, insertParams(s));
  }

  /** 複数サンプルを 1 トランザクションで記録する (10 分サンプラの 1 周期分)。 */
  async insertMany(samples: CostUsageSampleInput[]): Promise<void> {
    if (samples.length === 0) return;
    await this.db.transaction(async (tx) => {
      for (const s of samples) await tx.exec(INSERT_SQL, insertParams(s));
    });
  }

  /** [sinceSec, nowSec] 範囲のサンプルを時刻昇順で返す。 */
  async listSince(sinceSec: number): Promise<CostUsageSampleRow[]> {
    return this.db.query<CostUsageSampleRow>(
      `SELECT id, ts, session_id, subsidiary_id, provider, context_tokens, cost_tokens
         FROM cost_usage_samples WHERE ts >= ? ORDER BY ts ASC`,
      [Math.floor(sinceSec)],
    );
  }

  /** retentionSec より古いサンプルを掃除する (長期肥大の抑制)。 */
  async pruneOlderThan(cutoffSec: number): Promise<number> {
    const r = await this.db.exec(`DELETE FROM cost_usage_samples WHERE ts < ?`, [Math.floor(cutoffSec)]);
    return r.changes;
  }
}
