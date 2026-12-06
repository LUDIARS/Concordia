import type Database from "better-sqlite3";

export interface DayReportRow {
  date_iso: string;
  generated_at: number;
  summary_md: string;
  bullets: string;             // JSON
  session_count: number;
  total_duration_sec: number;
  metadata: string | null;
}

export class DayReportsRepo {
  constructor(private readonly db: Database.Database) {}

  upsert(row: DayReportRow): void {
    this.db
      .prepare(
        `INSERT INTO day_reports(date_iso, generated_at, summary_md, bullets, session_count, total_duration_sec, metadata)
         VALUES (?, ?, ?, ?, ?, ?, ?)
         ON CONFLICT(date_iso) DO UPDATE SET
           generated_at = excluded.generated_at,
           summary_md = excluded.summary_md,
           bullets = excluded.bullets,
           session_count = excluded.session_count,
           total_duration_sec = excluded.total_duration_sec,
           metadata = excluded.metadata`,
      )
      .run(
        row.date_iso,
        row.generated_at,
        row.summary_md,
        row.bullets,
        row.session_count,
        row.total_duration_sec,
        row.metadata,
      );
  }

  find(date_iso: string): DayReportRow | null {
    return (
      (this.db.prepare(`SELECT * FROM day_reports WHERE date_iso = ?`).get(date_iso) as DayReportRow | undefined) ??
      null
    );
  }

  /**
   * 日報の拠点欄 (bullets.sites) を、 保存期間を過ぎた日 (cutoffDateIso より前) と旧版の形 (拠点のセッションの題名などを
   * 持つ `sessions`) の行から外し、 本文 (summary_md) も `rewriteSummary` で拠点の段落なしに書き換える。
   * 外した行数を返す (SPEC-FED-SITE-ACTIVITY-DELIVERIES)。
   */
  pruneSiteSections(
    cutoffDateIso: string,
    rewriteSummary: (summaryMd: string, bulletsWithoutSites: Record<string, unknown>, siteNames: string[]) => string,
  ): number {
    const rows = this.db
      .prepare(`SELECT date_iso, bullets, summary_md FROM day_reports WHERE bullets LIKE '%"sites"%'`)
      .all() as Array<{ date_iso: string; bullets: string; summary_md: string }>;
    const update = this.db.prepare(`UPDATE day_reports SET bullets = ?, summary_md = ? WHERE date_iso = ?`);
    let pruned = 0;
    for (const row of rows) {
      let bullets: Record<string, unknown>;
      try { bullets = JSON.parse(row.bullets) as Record<string, unknown>; } catch { continue; }
      const sites = bullets.sites;
      if (!Array.isArray(sites)) continue;
      const legacy = sites.some((site) => site && typeof site === "object" && ("sessions" in site || "results" in site || "prs" in site));
      if (row.date_iso >= cutoffDateIso && !legacy) continue;
      const siteNames = sites
        .map((site) => (site && typeof site === "object" ? (site as { site_name?: unknown }).site_name : undefined))
        .filter((name): name is string => typeof name === "string");
      delete bullets.sites;
      update.run(JSON.stringify(bullets), rewriteSummary(row.summary_md, bullets, siteNames), row.date_iso);
      pruned += 1;
    }
    return pruned;
  }

  list(limit = 30): DayReportRow[] {
    return this.db
      .prepare(`SELECT * FROM day_reports ORDER BY date_iso DESC LIMIT ?`)
      .all(limit) as DayReportRow[];
  }
}
