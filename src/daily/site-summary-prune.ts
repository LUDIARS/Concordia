/**
 * 日報の本文 (summary_md) から拠点の段落を外す (純関数)。
 *
 * 保存期間を過ぎた日・旧版の形の日報は、 bullets.sites と一緒に本文の拠点の段落も消す
 * (別アカウント方針 再レビュー 中 1)。 見出し (`## 拠点: ...` など) で区切られた段落だけを外し、
 * それで拠点の記述が残らないと言えないとき (AI の本文で段落を特定できないとき) は、 本文を
 * 拠点の欄の無い template で作り直す。
 *
 * @implements spec/feature/federation-link.md §配送したタスクだけ・表の項目だけにする (SPEC-FED-SITE-ACTIVITY-DELIVERIES)
 */
import type { DayBullets } from "./aggregator.js";
import { templateDaySummary } from "./generator.js";

const SITE_HEADING = /^(#{1,6})\s*拠点/;
const HEADING = /^(#{1,6})\s/;

/** 拠点の見出しで始まる段落を外す。 外した後も拠点の記述が残りそうなら null (作り直しが要る)。 */
export function stripSiteParagraphs(summaryMd: string, siteNames: readonly string[]): string | null {
  const kept: string[] = [];
  let skipLevel: number | null = null;
  for (const line of summaryMd.split(/\r?\n/)) {
    const heading = HEADING.exec(line);
    if (skipLevel !== null) {
      if (!heading || heading[1]!.length > skipLevel) continue;
      skipLevel = null;
    }
    const site = SITE_HEADING.exec(line);
    if (site) {
      skipLevel = site[1]!.length;
      continue;
    }
    kept.push(line);
  }
  const text = kept.join("\n").replace(/\n{3,}/g, "\n\n").trim();
  const lower = text.toLowerCase();
  const mentionsSite = text.includes("拠点")
    || siteNames.some((name) => name.trim().length >= 2 && lower.includes(name.trim().toLowerCase()));
  return mentionsSite ? null : text;
}

/** 本文を拠点の段落なしにする。 段落を特定できなければ、 拠点の欄を除いた bullets から template で作り直す。 */
export function rewriteSummaryWithoutSites(summaryMd: string, bulletsWithoutSites: Record<string, unknown>, siteNames: readonly string[]): string {
  const stripped = stripSiteParagraphs(summaryMd, siteNames);
  if (stripped !== null) return stripped;
  try {
    return templateDaySummary(bulletsWithoutSites as unknown as DayBullets);
  } catch {
    return "(拠点の作業を含む本文は保存期間を過ぎたため消去しました)";
  }
}
