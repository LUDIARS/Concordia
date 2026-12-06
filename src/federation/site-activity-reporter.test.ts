import { describe, expect, it, vi } from "vitest";
import { deliveredSessionsOf, reportSiteActivityOnce } from "./site-activity-reporter.js";
import type { SiteDayActivity } from "../daily/site-activity.js";
import type { SessionRow } from "../shared/types.js";

const NOW = new Date(2026, 9, 14, 9, 0, 0);
const HQ_THREAD = "222222222222222222";

const row = (patch: Partial<SessionRow> = {}) => ({
  id: "s-1", provider: "claude-code", repo_path: "Concordia", repo_origin: null, branch: "feat/a", host: "mac",
  started_at: 0, ended_at: 60, status: "ended", last_seen_at: 60, current_task: "拠点の作業", transcript_path: null,
  metadata: null, ws_clients: 0, target_project: null, ...patch,
}) as unknown as SessionRow;

/** s-1 だけが本社から配送されたセッション。 */
const deliveryIdOf = (session: SessionRow) => (session.id === "s-1" ? HQ_THREAD : null);

describe("reportSiteActivityOnce", () => {
  it("本社 (拠点ロールでない) では何も送らない", async () => {
    const send = vi.fn(() => true);
    const listSessionsInRange = vi.fn(() => []);
    expect(await reportSiteActivityOnce({ isSiteRole: () => false, listSessionsInRange, deliveryIdOf, send, now: () => NOW })).toEqual([]);
    expect(send).not.toHaveBeenCalled();
    expect(listSessionsInRange).not.toHaveBeenCalled();
  });

  it("拠点ロールでは今日と昨日の記録を送る", async () => {
    const send = vi.fn((_report: SiteDayActivity) => true);
    const sent = await reportSiteActivityOnce({ isSiteRole: () => true, listSessionsInRange: () => [], deliveryIdOf, send, now: () => NOW });
    expect(sent).toEqual(["2026-10-14", "2026-10-13"]);
    expect(send.mock.calls.map(([report]) => report.date_iso)).toEqual(["2026-10-14", "2026-10-13"]);
  });

  it("本社との接続が切れていて送れなかった日は送信済みにしない", async () => {
    const sent = await reportSiteActivityOnce({ isSiteRole: () => true, listSessionsInRange: () => [], deliveryIdOf, send: () => false, now: () => NOW });
    expect(sent).toEqual([]);
  });

  it("本社が配送したセッションだけを送り、 持ち主が自分で始めたセッションは数えもしない (C5)", async () => {
    const reports: SiteDayActivity[] = [];
    const listSessionPrs = vi.fn(async () => new Map());
    await reportSiteActivityOnce({
      isSiteRole: () => true,
      listSessionsInRange: () => [row(), row({ id: "own-1", current_task: "自分の作業" }), row({ id: "own-2" })],
      deliveryIdOf,
      listSessionPrs,
      send: (report) => { reports.push(report); return true; },
      now: () => NOW,
    });
    expect(reports[0]?.delivery_count).toBe(1);
    expect(reports[0]?.deliveries).toEqual([{ delivery_id: HQ_THREAD, status: "ended", started_at: 0, ended_at: 60 }]);
    expect(JSON.stringify(reports)).not.toContain("自分の作業");
    // PR も配送したセッションの分しか引かない。
    expect(listSessionPrs).toHaveBeenCalledWith(["s-1", "s-1"]);
  });

  it("配送したセッションの結果の参照 (PR の URL / local PR の ID) を載せて送る", async () => {
    const reports: SiteDayActivity[] = [];
    const pr = { source: "local" as const, repo: "LUDIARS/Concordia", number: 3, title: "拠点の PR", state: "open", url: null };
    await reportSiteActivityOnce({
      isSiteRole: () => true,
      listSessionsInRange: () => [row()],
      deliveryIdOf,
      listSessionPrs: async () => new Map([["s-1", [pr]]]),
      send: (report) => { reports.push(report); return true; },
      now: () => NOW,
    });
    expect(reports[0]?.deliveries[0]?.results).toEqual([{ kind: "site-artifact", id: "local-pr:3" }]);
    expect(JSON.stringify(reports)).not.toContain("拠点の PR");
  });

  it("PR の取得に失敗しても結果の参照なしで記録を送る", async () => {
    const reports: SiteDayActivity[] = [];
    const sent = await reportSiteActivityOnce({
      isSiteRole: () => true,
      listSessionsInRange: () => [row()],
      deliveryIdOf,
      listSessionPrs: async () => { throw new Error("revisor down"); },
      send: (report) => { reports.push(report); return true; },
      now: () => NOW,
    });
    expect(sent).toEqual(["2026-10-14", "2026-10-13"]);
    expect(reports[0]?.deliveries[0]).not.toHaveProperty("results");
  });

  it("deliveredSessionsOf keeps only HQ-delivered sessions", () => {
    expect(deliveredSessionsOf([row(), row({ id: "own" })], deliveryIdOf).map((d) => d.deliveryId)).toEqual([HQ_THREAD]);
  });
});
