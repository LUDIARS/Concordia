import { describe, expect, it } from "vitest";
import { createSiteActivityStore, SITE_ACTIVITY_RETENTION_SEC } from "./site-activity-store.js";
import type { SiteDayActivity } from "../daily/site-activity.js";

function memory() {
  const values = new Map<string, string>();
  return { get: (key: string) => values.get(key) ?? null, set: (key: string, value: string) => { values.set(key, value); }, values };
}

const report = (date: string, count: number): SiteDayActivity => ({ date_iso: date, generated_at: 1, delivery_count: count, deliveries: [] });
const NOW = 1_000_000_000;

describe("site activity store", () => {
  it("同じ拠点・日付は後着で上書きし、 日付ごとに引ける", () => {
    const store = createSiteActivityStore(memory(), undefined, { nowSec: () => NOW });
    store.record("mac", "Mac", report("2026-10-14", 1), NOW - 40);
    store.record("mac", "Mac", report("2026-10-14", 3), NOW - 30);
    store.record("aws", "AWS", report("2026-10-14", 2), NOW - 20);
    store.record("mac", "Mac", report("2026-10-13", 5), NOW - 10);

    const today = store.listForDate("2026-10-14");
    expect(today.map((e) => [e.site_id, e.report.delivery_count]).sort()).toEqual([["aws", 2], ["mac", 3]]);
    expect(store.listForDate("2026-10-13").map((e) => e.report.delivery_count)).toEqual([5]);
  });

  it("壊れた保存値は空として扱い、 次の記録で書き直す", () => {
    const settings = memory();
    settings.set("federation.hq.site_activity", "{not json");
    const store = createSiteActivityStore(settings);
    expect(store.listForDate("2026-10-14")).toEqual([]);
    store.record("mac", "Mac", report("2026-10-14", 1));
    expect(store.listForDate("2026-10-14")).toHaveLength(1);
  });

  it("保存期間 (既定 180 日) を過ぎた記録は読まず、 次の記録で消す", () => {
    const settings = memory();
    let now = NOW;
    const store = createSiteActivityStore(settings, undefined, { nowSec: () => now });
    store.record("mac", "Mac", report("2026-01-01", 1), NOW);
    now = NOW + SITE_ACTIVITY_RETENTION_SEC + 1;
    expect(store.listForDate("2026-01-01")).toEqual([]);
    store.record("mac", "Mac", report("2026-07-01", 1));
    expect(settings.get("federation.hq.site_activity")).not.toContain("2026-01-01");
  });

  it("旧版の形 (題名・リポジトリを含む sessions) の記録は読まず、 次の記録で消す", () => {
    const settings = memory();
    settings.set("federation.hq.site_activity", JSON.stringify({
      "mac:2026-10-14": { site_id: "mac", site_name: "Mac", received_at: NOW, report: { date_iso: "2026-10-14", session_count: 1, sessions: [{ title: "古い題名" }] } },
    }));
    const store = createSiteActivityStore(settings, undefined, { nowSec: () => NOW });
    expect(store.listForDate("2026-10-14")).toEqual([]);
    store.record("aws", "AWS", report("2026-10-14", 0), NOW);
    expect(settings.get("federation.hq.site_activity")).not.toContain("古い題名");
  });
});
