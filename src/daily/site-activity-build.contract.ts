/** @implements SPEC-FED-SITE-ACTIVITY */
/** site-activity-prs-C-2: the built report fits the byte budget and the result caps, keeps the total count, and carries only table fields. */
interface Delivery { results?: unknown[]; [key: string]: unknown }
interface Report { delivery_count: number; deliveries: Delivery[] }

const DELIVERY_KEYS = new Set(["delivery_id", "status", "started_at", "ended_at", "results"]);

export default {
  post(result: unknown, _date: string, delivered: readonly unknown[], _now?: number, _limit?: number, _prsOf?: unknown, maxBytes?: number): boolean {
    const report = result as Report | null;
    if (!report || !Array.isArray(report.deliveries) || report.delivery_count !== delivered.length) return false;
    const bytes = Buffer.byteLength(JSON.stringify({ v: 1, type: "activity-report", ...report }), "utf8");
    if (bytes > (maxBytes ?? 48 * 1024)) return false;
    let total = 0;
    for (const d of report.deliveries) {
      if (Object.keys(d).some((key) => !DELIVERY_KEYS.has(key))) return false;
      const n = d.results?.length ?? 0;
      if (n > 5) return false;
      total += n;
    }
    return total <= 120;
  },
};
