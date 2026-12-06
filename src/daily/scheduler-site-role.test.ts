import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { SessionsRepo } from "../db/sessions-repo.js";
import type { DayReportsRepo } from "../db/day-reports-repo.js";
import { startDailyScheduler } from "./scheduler.js";
import { generateDayReport } from "./generator.js";
import { buildSiteDayActivity, type DeliveredSession } from "./site-activity.js";
import type { SessionRow } from "../shared/types.js";

// 日報は本社だけで作る (2026-10-14 neco 指示、 SPEC-FED-SITE-ACTIVITY)。
describe("daily report on HQ and sites", () => {
  beforeEach(() => { vi.stubEnv("CONCORDIA_DISABLE_CLAUDE", "1"); });
  afterEach(() => { vi.unstubAllEnvs(); });

  const sessions = { listSessionsInRange: () => [], allEvents: () => [] } as unknown as SessionsRepo;

  it("拠点ロールでは日報を生成しない", async () => {
    const upsert = vi.fn();
    const dayReports = { find: () => null, upsert } as unknown as DayReportsRepo;
    const handle = startDailyScheduler({ sessions, dayReports, isSiteRole: () => true });
    try {
      await handle.runOnce("2026-10-14");
    } finally {
      handle.stop();
    }
    expect(upsert).not.toHaveBeenCalled();
  });

  const delivered: DeliveredSession[] = [{
    deliveryId: "222222222222222222",
    session: {
      id: "s-1", provider: "claude-code", repo_path: "Concordia", repo_origin: null, branch: "feat/a", host: "mac",
      started_at: 0, ended_at: 60, status: "ended", last_seen_at: 60, current_task: "拠点の作業", transcript_path: null,
      metadata: null, ws_clients: 0, target_project: null,
    } as unknown as SessionRow,
  }];

  it("本社では本社が配送したタスクの記録を拠点ごとの欄として載せる", async () => {
    const report = await generateDayReport("2026-10-14", sessions, [{
      site_id: "mac",
      site_name: "Mac",
      received_at: 1,
      report: buildSiteDayActivity("2026-10-14", delivered),
    }]);
    const bullets = JSON.parse(report.bullets) as { sites?: Array<{ site_name: string; delivery_count: number }> };
    expect(bullets.sites).toEqual([expect.objectContaining({ site_name: "Mac", delivery_count: 1 })]);
    // 本社の集計値には拠点のセッションを混ぜない。
    expect(report.session_count).toBe(0);
    expect(report.summary_md).toContain("## 拠点: Mac");
    expect(report.summary_md).toContain("<#222222222222222222> (ended)");
    // 拠点のセッションの題名・ブランチは本社に届かない。
    expect(report.summary_md).not.toContain("拠点の作業");
    expect(report.summary_md).not.toContain("feat/a");
  });

  it("拠点の欄には結果の件数だけ載せ、 結果の URL・題名は日報に残さない (高 5)", async () => {
    const pr = { source: "github" as const, repo: "LUDIARS/Concordia", number: 42, title: "拠点の PR", state: "open", url: "https://github.com/LUDIARS/Concordia/pull/42" };
    const report = await generateDayReport("2026-10-14", sessions, [{
      site_id: "mac",
      site_name: "Mac",
      received_at: 1,
      report: buildSiteDayActivity("2026-10-14", delivered, 100, undefined, () => [pr]),
    }]);
    const bullets = JSON.parse(report.bullets) as { sites?: Array<{ result_count: number; results?: unknown }> };
    expect(bullets.sites?.[0]?.result_count).toBe(1);
    expect(bullets.sites?.[0]?.results).toBeUndefined();
    expect(report.summary_md).not.toContain(pr.url);
    expect(report.summary_md).not.toContain("拠点の PR");
  });
});
