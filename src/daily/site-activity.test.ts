import { describe, expect, it } from "vitest";
import type { SessionRow } from "../shared/types.js";
import { activityReportBytes, buildSiteDayActivity, normalizeActivityResultUrl, summarizeSiteActivity, toActivityResults, type DeliveredSession, type SiteActivityEntry } from "./site-activity.js";
import type { SessionPr } from "./site-activity-prs.js";
import {
  ACTIVITY_DELIVERY_MAX_RESULTS,
  ACTIVITY_REPORT_MAX_BYTES,
  ACTIVITY_REPORT_MAX_DELIVERIES,
  ACTIVITY_REPORT_MAX_RESULTS,
  parseFederationFrame,
  serializeFederationFrame,
} from "../federation/protocol.js";

const THREAD = "222222222222222222";

function session(patch: Partial<SessionRow>): SessionRow {
  return {
    id: "s-1",
    provider: "claude-code",
    repo_path: "E:/Document/Ars/Concordia",
    repo_origin: null,
    branch: "feat/private-topic",
    host: "site-pc",
    started_at: 1_000,
    ended_at: 1_600,
    status: "ended",
    last_seen_at: 1_600,
    current_task: "日報の修正",
    transcript_path: null,
    metadata: JSON.stringify({ secret: "do-not-send" }),
    ws_clients: 0,
    target_project: null,
    ...patch,
  } as SessionRow;
}

const delivered = (patch: Partial<SessionRow>, deliveryId = THREAD): DeliveredSession => ({ deliveryId, session: session(patch) });

const githubPr = (n: number): SessionPr => ({ source: "github", repo: "LUDIARS/Concordia", number: n, title: `PR ${n}`, state: "merged", url: `https://github.com/LUDIARS/Concordia/pull/${n}` });

describe("buildSiteDayActivity (C5: 設計 v0.4 §6 の送信項目表)", () => {
  it("送るのは配送 ID・状態・開始と終了の時刻だけ。 題名・リポジトリ・ブランチ・provider・metadata は送らない", () => {
    const report = buildSiteDayActivity("2026-10-14", [delivered({})], 9_999);
    expect(report).toEqual({
      date_iso: "2026-10-14",
      generated_at: 9_999,
      delivery_count: 1,
      deliveries: [{ delivery_id: THREAD, status: "ended", started_at: 1_000, ended_at: 1_600 }],
    });
    const wire = JSON.stringify(report);
    for (const leaked of ["do-not-send", "日報の修正", "Concordia", "feat/private-topic", "claude-code", "s-1"]) {
      expect(wire).not.toContain(leaked);
    }
  });

  it("表に無い項目を持たない (キーの許可リスト)", () => {
    const report = buildSiteDayActivity("2026-10-14", [delivered({}, "11111"), delivered({ id: "s-2" }, "22222")], 1, undefined, () => [githubPr(1)]);
    for (const d of report.deliveries) {
      expect(Object.keys(d).sort()).toEqual(["delivery_id", "ended_at", "results", "started_at", "status"]);
    }
    expect(Object.keys(report).sort()).toEqual(["date_iso", "deliveries", "delivery_count", "generated_at"]);
  });

  it("新しい順に上限まで載せ、 総数は delivery_count に残す", () => {
    const rows = [1, 2, 3].map((n) => delivered({ id: `s-${n}`, started_at: n * 100 }, `${n}0000`));
    const report = buildSiteDayActivity("2026-10-14", rows, 0, 2);
    expect(report.delivery_count).toBe(3);
    expect(report.deliveries.map((d) => d.delivery_id)).toEqual(["30000", "20000"]);
  });

  it("実行中は ended_at を null で送る", () => {
    const report = buildSiteDayActivity("2026-10-14", [delivered({ ended_at: null, status: "active" })]);
    expect(report.deliveries[0]).toEqual({ delivery_id: THREAD, status: "active", started_at: 1_000, ended_at: null });
  });

  it("結果の参照は GitHub の https URL と local PR の ID だけ (題名・リポジトリ名は送らない)", () => {
    const local: SessionPr = { source: "local", repo: "LUDIARS/Secret", number: 7, title: "秘密の題名", state: "open", url: null };
    const insecure: SessionPr = { ...githubPr(2), url: "http://example.invalid/pr/2" };
    expect(toActivityResults([githubPr(1), local, insecure, githubPr(1)])).toEqual([
      { kind: "url", url: "https://github.com/LUDIARS/Concordia/pull/1" },
      { kind: "site-artifact", id: "local-pr:7" },
    ]);
    const report = buildSiteDayActivity("2026-10-14", [delivered({})], 1, undefined, () => [local]);
    expect(JSON.stringify(report)).not.toContain("秘密の題名");
    expect(JSON.stringify(report)).not.toContain("LUDIARS/Secret");
  });

  it("結果の参照は 1 件あたり・報告全体の上限まで、 新しいものから載せる", () => {
    const many = Array.from({ length: 10 }, (_, i) => githubPr(i + 1));
    const rows = Array.from({ length: 30 }, (_, i) => delivered({ id: `s-${i}`, started_at: 10_000 - i }, `${100000 + i}`));
    const report = buildSiteDayActivity("2026-10-14", rows, 9_999, undefined, () => many, Number.MAX_SAFE_INTEGER);
    expect(report.deliveries[0]?.results).toHaveLength(ACTIVITY_DELIVERY_MAX_RESULTS);
    expect(report.deliveries.reduce((n, d) => n + (d.results?.length ?? 0), 0)).toBe(ACTIVITY_REPORT_MAX_RESULTS);
    expect(report.deliveries.at(-1)).not.toHaveProperty("results");
  });

  it("直列化が上限バイトを超えるときは古い記録から落とし、 総数は残す", () => {
    const longUrl = (n: number): SessionPr => ({ ...githubPr(n), url: `https://github.com/LUDIARS/Concordia/pull/${n}?${"q".repeat(250)}` });
    const rows = Array.from({ length: ACTIVITY_REPORT_MAX_DELIVERIES }, (_, i) => delivered({ id: `s-${i}`, started_at: 10_000 - i }, `${100000 + i}`));
    const report = buildSiteDayActivity("2026-10-14", rows, 9_999, undefined, () => [longUrl(1), longUrl(2)], 8 * 1024);
    expect(activityReportBytes(report)).toBeLessThanOrEqual(8 * 1024);
    expect(report.deliveries.length).toBeLessThan(ACTIVITY_REPORT_MAX_DELIVERIES);
    expect(report.deliveries[0]?.delivery_id).toBe("100000");
    expect(report.delivery_count).toBe(ACTIVITY_REPORT_MAX_DELIVERIES);
    expect(ACTIVITY_REPORT_MAX_BYTES).toBeGreaterThan(8 * 1024);
  });

  it("新しい形は wire で通り、 旧版の形 (sessions・題名) は通らない", () => {
    const report = buildSiteDayActivity("2026-10-14", [delivered({})], 1, undefined, () => [githubPr(1)]);
    expect(parseFederationFrame(serializeFederationFrame({ type: "activity-report", ...report })).ok).toBe(true);
    const legacy = JSON.stringify({
      v: 1, type: "activity-report", date_iso: "2026-10-14", generated_at: 1, session_count: 1,
      sessions: [{ id: "x", title: "題名", repo: "r", branch: "b", provider: "codex", status: "ended", started_at: 1, ended_at: 2, duration_sec: 1 }],
    });
    expect(parseFederationFrame(legacy).ok).toBe(false);
    const extraKey = JSON.stringify({
      v: 1, type: "activity-report", date_iso: "2026-10-14", generated_at: 1, delivery_count: 1,
      deliveries: [{ delivery_id: THREAD, status: "ended", started_at: 1, ended_at: 2, title: "題名" }],
    });
    expect(parseFederationFrame(extraKey).ok).toBe(false);
  });
});

describe("normalizeActivityResultUrl (中 7)", () => {
  it("keeps only GitHub pull / issue / commit URLs and drops userinfo, query and fragment", () => {
    expect(normalizeActivityResultUrl("https://user:token@github.com/owner/repo/pull/12?x=1#frag")).toBe("https://github.com/owner/repo/pull/12");
    expect(normalizeActivityResultUrl("https://github.com/owner/repo/issues/3/")).toBe("https://github.com/owner/repo/issues/3");
    expect(normalizeActivityResultUrl("https://github.com/owner/repo/commit/0123abcd")).toBe("https://github.com/owner/repo/commit/0123abcd");
    expect(normalizeActivityResultUrl("https://github.com/owner/repo/blob/main/.env")).toBeNull();
    expect(normalizeActivityResultUrl("https://example.invalid/owner/repo/pull/1")).toBeNull();
    expect(normalizeActivityResultUrl("http://github.com/owner/repo/pull/1")).toBeNull();
    expect(normalizeActivityResultUrl("not a url")).toBeNull();
  });
});

describe("summarizeSiteActivity", () => {
  it("拠点名順に、 件数・状態・結果の件数をまとめる (合計時間と結果の URL は載せない: 中 12・高 5)", () => {
    const entry = (siteId: string, siteName: string): SiteActivityEntry => ({
      site_id: siteId,
      site_name: siteName,
      received_at: 1,
      report: buildSiteDayActivity("2026-10-14", [delivered({ id: `${siteId}-1` }), delivered({ id: `${siteId}-2`, ended_at: null }, "999999")], 1, undefined, () => [githubPr(1)]),
    });
    const sites = summarizeSiteActivity([entry("mac", "Mac"), entry("aws", "AWS")]);
    expect(sites.map((s) => s.site_name)).toEqual(["AWS", "Mac"]);
    expect(sites[0]).toMatchObject({ delivery_count: 2, result_count: 1 });
    expect(sites[0]).not.toHaveProperty("total_duration_sec");
    expect(sites[0]).not.toHaveProperty("results");
    expect(sites[0]!.deliveries.map((d) => d.status)).toHaveLength(2);
  });
});
