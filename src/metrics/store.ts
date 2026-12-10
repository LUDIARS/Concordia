/**
 * host_metrics (スナップショット時系列) の保存・読み出し・剪定。
 */

import type { DbQueryable } from "../db/port/types.js";
import { queryOne } from "../db/port/db-port.js";
import type { HostSnapshot } from "./collector.js";

export class MetricsStore {
  constructor(private readonly db: DbQueryable) {}

  async insert(snapshot: HostSnapshot): Promise<void> {
    await this.db.exec(`INSERT INTO host_metrics(sampled_at, payload) VALUES (?, ?)`, [snapshot.sampled_at, JSON.stringify(snapshot)]);
  }

  /** 最新スナップショット (無ければ null)。 */
  async latest(): Promise<HostSnapshot | null> {
    const row = await queryOne<{ payload: string }>(this.db, `SELECT payload FROM host_metrics ORDER BY sampled_at DESC LIMIT 1`);
    if (!row) return null;
    try {
      return JSON.parse(row.payload) as HostSnapshot;
    } catch {
      return null;
    }
  }

  /** 指定 session の RSS 時系列 (sparkline 用)。 [{t, rss}] 昇順。 */
  async sessionSeries(sessionId: string, sinceMs: number): Promise<Array<{ t: number; rss: number }>> {
    const rows = await this.db.query<{ t: number; payload: string }>(`SELECT sampled_at AS t, payload FROM host_metrics WHERE sampled_at >= ? ORDER BY sampled_at ASC`, [sinceMs]);
    const out: Array<{ t: number; rss: number }> = [];
    for (const r of rows) {
      try {
        const snap = JSON.parse(r.payload) as HostSnapshot;
        const s = snap.sessions.find((x) => x.session_id === sessionId);
        if (s) out.push({ t: r.t, rss: s.rss });
      } catch { /* skip */ }
    }
    return out;
  }

  /** retention より古い行を削除。 */
  async prune(olderThanMs: number): Promise<number> {
    const r = await this.db.exec(`DELETE FROM host_metrics WHERE sampled_at < ?`, [olderThanMs]);
    return r.changes ?? 0;
  }
}
