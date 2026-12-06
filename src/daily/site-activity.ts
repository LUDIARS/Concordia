/**
 * 本社が拠点へ配送したタスクの記録 (SPEC-FED-SITE-ACTIVITY)。
 *
 * 日報は本社だけが作る (2026-10-14 neco 指示)。 拠点は「本社が配送したタスク」のその日の記録を本社へ送り、
 * 本社の日報に拠点ごとの欄として載せる。 送る項目は設計 v0.4 §6「Worker から本社へ送る項目」の表の
 * 「Cc が配送した指令の ID・状態・開始と終了の時刻・結果の参照」だけ (別アカウント方針レビュー C5)。
 * 拠点の持ち主が自分で始めたセッションは載せない。 題名・リポジトリ・ブランチ・provider は送らない。
 * ここは拠点側の組み立てと本社側の要約を持つ純関数だけ。
 */
import type { SessionRow } from "../shared/types.js";
import {
  ACTIVITY_DELIVERY_MAX_RESULTS,
  ACTIVITY_REPORT_MAX_BYTES,
  ACTIVITY_REPORT_MAX_DELIVERIES,
  ACTIVITY_REPORT_MAX_RESULTS,
  ACTIVITY_RESULT_URL,
  type FederationActivityDelivery,
  type FederationActivityResult,
} from "../federation/protocol.js";
import type { SessionPr } from "./site-activity-prs.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:6fe04ad2 */
import augurContract_31a41e23 from './site-activity-build.contract.js'; /* augur-inject:contract-predicate:c8a191ea */

export interface SiteDayActivity {
  date_iso: string;
  generated_at: number;
  delivery_count: number;
  deliveries: FederationActivityDelivery[];
}

/** 本社が受け取った 1 拠点・1 日の記録。 */
export interface SiteActivityEntry {
  site_id: string;
  site_name: string;
  received_at: number;
  report: SiteDayActivity;
}

/** 拠点のセッションのうち、 本社が配送したもの (配送 ID = 本社が起動を渡したスレッドの ID)。 */
export interface DeliveredSession {
  deliveryId: string;
  session: SessionRow;
}

/** 日報の bullets に載せる拠点ごとの要約。 */
export interface SiteDayBullets {
  site_id: string;
  site_name: string;
  delivery_count: number;
  /**
   * 配送したタスクはスレッドの参照と状態だけ。 day_reports (保存期間なし) と日報の AI 入力に、 結果の URL
   * (非公開リポジトリ名を含み得る) や時刻を残さない (別アカウント方針レビュー 高 5)。
   */
  deliveries: Array<Pick<FederationActivityDelivery, "delivery_id" | "status">>;
  /** 結果の参照の数 (同じものは 1 件)。 URL そのものは本社の拠点の記録 (180 日) にだけ残る。 */
  result_count: number;
}

/** 1 報告を直列化したときの UTF-8 バイト数 (本社の受信上限と比べる)。 */
export function activityReportBytes(report: SiteDayActivity): number {
  return Buffer.byteLength(JSON.stringify({ v: 1, type: "activity-report", ...report }), "utf8");
}

/**
 * 結果の参照に載せる URL へ正規化する。 GitHub の PR・issue・commit だけを通し、 利用者情報・クエリ・
 * フラグメントを落とす。 形が違えば null (載せない)。 リポジトリ名は URL に残る (非公開でも)。
 */
export function normalizeActivityResultUrl(raw: string | null | undefined): string | null {
  if (!raw) return null;
  let parsed: URL;
  try { parsed = new URL(raw); } catch { return null; }
  if (parsed.protocol !== "https:" || parsed.hostname !== "github.com" || parsed.port) return null;
  const url = `https://github.com${parsed.pathname.replace(/\/+$/, "")}`;
  return ACTIVITY_RESULT_URL.test(url) ? url : null;
}

/**
 * 拠点の中で集めた PR を、 本社へ送る結果の参照にする。 GitHub は正規化した URL だけ、 local PR は番号の ID だけ。
 * 題名・状態は送らない。 リポジトリ名は GitHub の URL に含まれる (非公開リポジトリでも本社に届く)。
 */
export function toActivityResults(prs: readonly SessionPr[]): FederationActivityResult[] {
  const results: FederationActivityResult[] = [];
  const seen = new Set<string>();
  for (const pr of prs) {
    const url = pr.source === "github" ? normalizeActivityResultUrl(pr.url) : null;
    const result: FederationActivityResult | null = pr.source === "github"
      ? (url ? { kind: "url", url } : null)
      : { kind: "site-artifact", id: `local-pr:${pr.number}` };
    if (!result) continue;
    const key = result.kind === "url" ? result.url : result.id;
    if (seen.has(key)) continue;
    seen.add(key);
    results.push(result);
  }
  return results;
}

/**
 * 配送したタスクの記録を作る。 新しい順に上限まで載せ、 総数は delivery_count に残す。
 * 結果の参照は 1 件ごと・報告全体の上限まで新しいものから載せ、 直列化が上限バイトを超えるときは
 * 古い記録から落とす (本社の受信上限を超えると連合リンクごと切れるため)。
 */
export function buildSiteDayActivity(
  date_iso: string,
  delivered: readonly DeliveredSession[],
  nowSec: number = Math.floor(Date.now() / 1000),
  limit: number = ACTIVITY_REPORT_MAX_DELIVERIES,
  prsOf: (sessionId: string) => readonly SessionPr[] = () => [],
  maxBytes: number = ACTIVITY_REPORT_MAX_BYTES,
): SiteDayActivity {
  const ordered = [...delivered].sort((a, b) => b.session.started_at - a.session.started_at);
  let resultBudget = ACTIVITY_REPORT_MAX_RESULTS;
  const report: SiteDayActivity = {
    date_iso,
    generated_at: nowSec,
    delivery_count: delivered.length,
    deliveries: ordered.slice(0, Math.max(0, limit)).map(({ deliveryId, session }) => {
      const results = toActivityResults(prsOf(session.id)).slice(0, Math.min(ACTIVITY_DELIVERY_MAX_RESULTS, resultBudget));
      resultBudget -= results.length;
      return {
        delivery_id: deliveryId,
        status: session.status,
        started_at: Math.max(0, Math.floor(session.started_at)),
        ended_at: session.ended_at === null ? null : Math.max(0, Math.floor(session.ended_at)),
        ...(results.length ? { results } : {}),
      };
    }),
  };
  while (report.deliveries.length > 0 && activityReportBytes(report) > maxBytes) report.deliveries.pop();
  return report;
}
// @ts-expect-error augur-inject
buildSiteDayActivity = contract(buildSiteDayActivity, { ...augurContract_31a41e23, contractId: 'site-activity-prs-C-2', mode: 'observe', sample: 1, where: 'src/daily/site-activity.ts:63', rule: 'contract-wrap', id: '31a41e23' }); /* augur-inject:contract-wrap:31a41e23 */

function resultKey(result: FederationActivityResult): string {
  return result.kind === "url" ? `url:${result.url}` : `artifact:${result.id}`;
}

/** 本社で受け取った記録を日報の拠点欄にする。 拠点名順で並べる。 */
export function summarizeSiteActivity(entries: readonly SiteActivityEntry[]): SiteDayBullets[] {
  return [...entries]
    .sort((a, b) => a.site_name.localeCompare(b.site_name) || a.site_id.localeCompare(b.site_id))
    .map((entry) => {
      const results = new Map<string, FederationActivityResult>();
      for (const d of entry.report.deliveries) {
        for (const result of d.results ?? []) if (!results.has(resultKey(result))) results.set(resultKey(result), result);
      }
      return {
        site_id: entry.site_id,
        site_name: entry.site_name,
        delivery_count: entry.report.delivery_count,
        deliveries: entry.report.deliveries.map((d) => ({ delivery_id: d.delivery_id, status: d.status })),
        result_count: results.size,
      };
    });
}
