/**
 * 拠点ロールで、 本社が配送したタスクの記録を本社へ定期送信する (SPEC-FED-SITE-ACTIVITY)。
 *
 * 日報は本社だけが作るので (2026-10-14 neco 指示)、 拠点は今日・昨日の記録を送り直し続ける。
 * 本社は同じ拠点・日付を後着で上書きするため、 送信が欠けても次の周期で追いつく。
 * 拠点ロールかどうかは周期ごとに見る (連合の設定は再起動なしで変わる)。
 *
 * 送るのは本社が配送したタスク (本社から起動を渡されたスレッドのセッション) だけで、 項目は設計 v0.4 §6 の
 * 表の「指令の ID・状態・開始と終了の時刻・結果の参照」に限る (別アカウント方針レビュー C5)。 拠点の持ち主が
 * 自分で始めたセッションは数えもしない。
 */
import { dayRange } from "../daily/aggregator.js";
import { buildSiteDayActivity, type DeliveredSession, type SiteDayActivity } from "../daily/site-activity.js";
import type { SessionPr } from "../daily/site-activity-prs.js";
import type { SessionRow } from "../shared/types.js";
import { createChildLogger } from "../shared/logger.js";
import { startSupervisedInterval } from "../shared/loop-bulkhead.js";
import type { Awaitable } from "../shared/awaitable.js";

const log = createChildLogger("federation/site-activity");
export const SITE_ACTIVITY_INTERVAL_MS = 30 * 60 * 1000;

export interface SiteActivityReporterDeps {
  isSiteRole: () => boolean;
  listSessionsInRange: (startTs: number, endTs: number) => Awaitable<SessionRow[]>;
  /** 本社が配送したセッションなら配送 ID (本社のスレッド ID)、 そうでなければ null (送らない)。 */
  deliveryIdOf: (session: SessionRow) => string | null;
  /** セッションごとの提出 PR。 未注入・失敗のときは結果の参照なしで送る (記録の送信は止めない)。 */
  listSessionPrs?: (sessionIds: readonly string[]) => Promise<Map<string, SessionPr[]>>;
  send: (report: SiteDayActivity) => boolean;
  now?: () => Date;
}

async function sessionPrsOf(deps: SiteActivityReporterDeps, sessionIds: readonly string[]): Promise<Map<string, SessionPr[]>> {
  if (!deps.listSessionPrs || sessionIds.length === 0) return new Map();
  try {
    return await deps.listSessionPrs(sessionIds);
  } catch (e) {
    log.warn({ err: (e as Error).message }, "site activity PR lookup failed; sending deliveries without results");
    return new Map();
  }
}

/** 本社が配送したセッションだけを残す。 */
export function deliveredSessionsOf(sessions: readonly SessionRow[], deliveryIdOf: (session: SessionRow) => string | null): DeliveredSession[] {
  return sessions.flatMap((session) => {
    const deliveryId = deliveryIdOf(session);
    return deliveryId ? [{ deliveryId, session }] : [];
  });
}

/** 1 周期分: 拠点ロールなら今日と昨日の記録を送る。 送れた日付を返す (テスト用)。 */
export async function reportSiteActivityOnce(deps: SiteActivityReporterDeps): Promise<string[]> {
  if (!deps.isSiteRole()) return [];
  const now = deps.now?.() ?? new Date();
  const yesterday = new Date(now);
  yesterday.setDate(yesterday.getDate() - 1);
  const days = [];
  for (const day of [dayRange(now), dayRange(yesterday)]) {
    days.push({ day, delivered: deliveredSessionsOf(await deps.listSessionsInRange(day.startTs, day.endTs), deps.deliveryIdOf) });
  }
  const prs = await sessionPrsOf(deps, days.flatMap(({ delivered }) => delivered.map((d) => d.session.id)));
  const sent: string[] = [];
  for (const { day, delivered } of days) {
    const report = buildSiteDayActivity(
      day.iso,
      delivered,
      Math.floor(now.getTime() / 1000),
      undefined,
      (sessionId) => prs.get(sessionId) ?? [],
    );
    if (deps.send(report)) sent.push(day.iso);
    else log.info({ date: day.iso }, "site activity report not sent (HQ link down); retry next tick");
  }
  return sent;
}

export function startSiteActivityReporter(deps: SiteActivityReporterDeps): { stop(): void } {
  const supervised = startSupervisedInterval("site-activity-reporter", async () => {
    await reportSiteActivityOnce(deps);
  }, {
    intervalMs: SITE_ACTIVITY_INTERVAL_MS,
    initialDelayMs: 60_000,
    log: { warn: (message) => log.warn(message) },
  });
  return { stop: () => supervised.stop() };
}
