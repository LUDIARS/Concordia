/** SPEC-FED-SITE-ACTIVITY-DELIVERIES: 日報の拠点欄は保存期間を過ぎたら外し、 旧版の形は起動時に外す (高 5)。 */
import { afterEach, describe, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { DayReportsRepo, type DayReportRow } from "./day-reports-repo.js";

const row = (dateIso: string, bullets: Record<string, unknown>, summary = "本文"): DayReportRow => ({
  date_iso: dateIso, generated_at: 1, summary_md: summary, bullets: JSON.stringify(bullets), session_count: 0, total_duration_sec: 0, metadata: null,
});

describe("DayReportsRepo.pruneSiteSections", () => {
  let db: ReturnType<typeof makeTestDb> | undefined;
  afterEach(() => { db?.close(); db = undefined; });

  it("removes the site section from old days and from the legacy shape, keeping everything else", async () => {
    db = makeTestDb();
    const repo = new DayReportsRepo(testDbPort(db));
    const current = [{ site_id: "site-a", site_name: "Site A", delivery_count: 1, deliveries: [], result_count: 0 }];
    await repo.upsert(row("2026-10-01", { highlights: ["a"], sites: current }, "本社の作業\n\n## 拠点: Site A\n- 配送したタスク: 1 件"));
    await repo.upsert(row("2026-11-30", { highlights: ["b"], sites: [{ site_id: "site-a", sessions: [{ title: "題名" }] }] }));
    await repo.upsert(row("2026-12-01", { highlights: ["c"], sites: current }));
    await repo.upsert(row("2026-12-02", { highlights: ["d"] }));

    const rewrite = vi.fn((summary: string, _bullets: Record<string, unknown>, names: string[]) => `${summary.split("\n")[0]} (${names.join(",")} 抜き)`);
    expect(await repo.pruneSiteSections("2026-11-15", rewrite)).toBe(2);
    expect(rewrite).toHaveBeenCalledWith(expect.stringContaining("## 拠点"), { highlights: ["a"] }, ["Site A"]);

    expect(JSON.parse((await repo.find("2026-10-01"))!.bullets)).toEqual({ highlights: ["a"] });
    expect(JSON.parse((await repo.find("2026-11-30"))!.bullets)).toEqual({ highlights: ["b"] });
    expect(JSON.parse((await repo.find("2026-12-01"))!.bullets)).toEqual({ highlights: ["c"], sites: current });
    expect((await repo.find("2026-10-01"))!.summary_md).toBe("本社の作業 (Site A 抜き)");
    expect((await repo.find("2026-12-01"))!.summary_md).toBe("本文");
    expect(await repo.pruneSiteSections("2026-11-15", rewrite)).toBe(0);
  });
});
