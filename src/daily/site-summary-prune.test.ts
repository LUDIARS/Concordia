/** SPEC-FED-SITE-ACTIVITY-DELIVERIES: 期限切れ・旧形式の日報は本文の拠点の段落も消す (再レビュー 中 1)。 */
import { describe, expect, it } from "vitest";
import { rewriteSummaryWithoutSites, stripSiteParagraphs } from "./site-summary-prune.js";

describe("stripSiteParagraphs", () => {
  it("removes site sections from the template body", () => {
    const template = [
      "# 2026-10-01 の日報 (template fallback)",
      "",
      "- session: 2 件",
      "",
      "## 拠点: Site A",
      "- 配送したタスク: 1 件",
      "- <#222222222222222222> (ended)",
    ].join("\n");
    expect(stripSiteParagraphs(template, ["Site A"])).toBe("# 2026-10-01 の日報 (template fallback)\n\n- session: 2 件");
  });

  it("removes a headed site section in the middle of an AI body and keeps the following sections", () => {
    const body = "## 全体\n本社の作業が進んだ\n\n### 拠点 Site A の作業\n2 件の配送\n\n## 明日\n続ける";
    expect(stripSiteParagraphs(body, ["Site A"])).toBe("## 全体\n本社の作業が進んだ\n\n## 明日\n続ける");
  });

  it("returns null when site text remains outside a site heading", () => {
    expect(stripSiteParagraphs("今日は Site A で 2 件動いた。", ["Site A"])).toBeNull();
    expect(stripSiteParagraphs("拠点の作業は 2 件。", [])).toBeNull();
  });
});

describe("rewriteSummaryWithoutSites", () => {
  it("rebuilds the body from the bullets without sites when the site paragraph cannot be found", () => {
    const bullets = {
      date_iso: "2026-10-01", session_count: 1, total_duration_sec: 60,
      outcomes: { ended: 1, lost: 0, abandoned: 0, active: 0 },
      repos: [], branches: [], files: { edited: [], created: [], deleted: [] }, events: {}, roles: {},
    };
    const rewritten = rewriteSummaryWithoutSites("今日は Site A で 2 件動いた。", bullets, ["Site A"]);
    expect(rewritten).toContain("template fallback");
    expect(rewritten).not.toContain("Site A");
  });

  it("falls back to a fixed note when the bullets are unreadable", () => {
    expect(rewriteSummaryWithoutSites("Site A の段落", {}, ["Site A"])).toContain("消去しました");
  });
});
