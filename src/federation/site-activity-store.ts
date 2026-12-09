/**
 * 本社が拠点から受け取ったその日の作業記録の台帳 (SPEC-FED-SITE-ACTIVITY)。
 *
 * 同じ拠点・日付は後着で上書きする (拠点は定期的に送り直す)。 Cc 再起動をまたいで保持するため
 * SettingsStore (schema_meta) に JSON で置き、 受信の古いものから捨てる。
 *
 * 保存期間: 中身はメタデータだけ (配送 ID・状態・時刻・結果の参照) なので、 設計 v0.4 §7 の案の 180 日で刈る
 * (SITE_ACTIVITY_RETENTION_SEC)。 期間の正本が決まったら (T8 の保存期間の仕組み) `retentionSec` で差し替える。
 */
import type { SettingsStore } from "../admin/settings-store.js";
import type { SiteActivityEntry, SiteDayActivity } from "../daily/site-activity.js";

export const HQ_SITE_ACTIVITY_KEY = "federation.hq.site_activity";
/** 拠点数 × 保持日数の上限。 日報は今日・昨日しか読まないので 2 週間分あれば足りる。 */
export const SITE_ACTIVITY_LIMIT = 300;
/** メタデータだけの記録の保存期間の案 (設計 v0.4 §6 の表・§7、 180 日)。 */
export const SITE_ACTIVITY_RETENTION_SEC = 180 * 24 * 60 * 60;

export interface SiteActivityStore {
  record(siteId: string, siteName: string, report: SiteDayActivity, receivedAt?: number): Promise<void>;
  listForDate(dateIso: string): SiteActivityEntry[];
  /**
   * 保存期間を過ぎた記録と旧版の形 (`sessions` を持つ) の記録・壊れた値を消して書き直す。 消した件数を返す。
   * 起動時と日次で呼ぶ (読むときに落とすだけでは保存値に残り続けるため)。
   */
  sweep(): Promise<number>;
}

function isEntry(value: unknown): value is SiteActivityEntry {
  if (!value || typeof value !== "object") return false;
  const entry = value as Partial<SiteActivityEntry>;
  return typeof entry.site_id === "string"
    && typeof entry.site_name === "string"
    && typeof entry.received_at === "number"
    && Boolean(entry.report)
    && typeof entry.report?.date_iso === "string"
    && Array.isArray(entry.report?.deliveries);
}

export function createSiteActivityStore(
  store: Pick<SettingsStore, "get" | "transaction">,
  settingsKey = HQ_SITE_ACTIVITY_KEY,
  options: { retentionSec?: number; nowSec?: () => number } = {},
): SiteActivityStore {
  const retentionSec = options.retentionSec ?? SITE_ACTIVITY_RETENTION_SEC;
  const nowSec = options.nowSec ?? (() => Math.floor(Date.now() / 1000));
  /** 保存期間を過ぎた記録は読まない (旧版の形 `sessions` の記録も isEntry で落ちる)。 */
  const parse = (raw: string | null): Record<string, SiteActivityEntry> => {
    const cutoff = nowSec() - retentionSec;
    const entries = Object.create(null) as Record<string, SiteActivityEntry>;
    try {
      const value = JSON.parse(raw ?? "{}") as unknown;
      if (!value || typeof value !== "object" || Array.isArray(value)) return entries;
      for (const [key, entry] of Object.entries(value)) {
        if (isEntry(entry) && entry.received_at >= cutoff) entries[key] = entry;
      }
    } catch {
      // 壊れた値は空として扱い、 次の記録で書き直す。
    }
    return entries;
  };
  const rawCount = (raw: string | null): number => {
    try {
      const value = JSON.parse(raw ?? "{}") as unknown;
      return value && typeof value === "object" && !Array.isArray(value) ? Object.keys(value).length : 1;
    } catch {
      return 1;
    }
  };
  return {
    sweep() {
      // 読んで書き戻すので、 書き込みのトランザクションで DB の値を読み直す (src/admin/settings-store.ts)。
      return store.transaction(async (tx) => {
        const raw = await tx.get(settingsKey);
        if (raw === null) return 0;
        const before = rawCount(raw);
        const kept = parse(raw);
        const removed = before - Object.keys(kept).length;
        if (removed > 0) await tx.set(settingsKey, JSON.stringify(kept));
        return removed;
      });
    },
    async record(siteId, siteName, report, receivedAt = nowSec()) {
      if (!siteId) throw new Error("site activity requires a site id");
      await store.transaction(async (tx) => {
        const all = parse(await tx.get(settingsKey));
        all[`${siteId}:${report.date_iso}`] = { site_id: siteId, site_name: siteName || siteId, received_at: receivedAt, report };
        const kept = Object.entries(all).sort((a, b) => b[1].received_at - a[1].received_at).slice(0, SITE_ACTIVITY_LIMIT);
        await tx.set(settingsKey, JSON.stringify(Object.fromEntries(kept)));
      });
    },
    listForDate(dateIso) {
      return Object.values(parse(store.get(settingsKey))).filter((entry) => entry.report.date_iso === dateIso);
    },
  };
}
