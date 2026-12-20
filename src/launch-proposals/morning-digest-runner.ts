/**
 * 朝のまとめ (定時ダイジェスト) のユースケースと定期ランナー。
 *
 * - 設定時刻以降・非深夜帯・当日未送信のときに期限切れ (`expirePending`) を反映した上で
 *   `pending` の提案を 1 通へまとめて管制チャンネルへ投稿する。
 * - 投稿成功後に当日日付キー (`YYYY-MM-DD`) を保存する。保存に失敗した場合は投稿を繰り返さず保存だけを再試行する。
 *
 * @implements spec/plan/2026-12-19-unattended-launch-and-owner-ticket.md — 朝のカード
 */
import { startSupervisedInterval, type SupervisedIntervalHandle } from "../shared/loop-bulkhead.js";
import {
  MORNING_DIGEST_LAST_SENT_DATE_KEY,
  MORNING_DIGEST_MAX_ITEMS_PER_KIND,
  decideMorningDigest,
  formatLocalDateKey,
  normalizeMorningDigestHour,
  renderMorningDigest,
  type MorningDigestDecision,
  type RenderMorningDigestInput,
} from "./morning-digest-policy.js";

export const MORNING_DIGEST_TICK_MS = 60 * 1000;

export type MorningDigestTickResult =
  | { readonly kind: "sent"; readonly dateKey: string; readonly count: number }
  | { readonly kind: "failed"; readonly dateKey: string; readonly reason: "post_failed" | "store_error" }
  | {
      readonly kind: "skip";
      readonly reason: "stopped" | "in_flight" | Extract<MorningDigestDecision, { kind: "skip" }>["reason"];
    };

export interface MorningDigestRunnerPorts {
  readonly expirePending: (nowMs: number) => Promise<number>;
  readonly readPending: (nowMs: number, perKindLimit: number) => Promise<
    Required<Pick<RenderMorningDigestInput, "proposals" | "counts">>
  >;
  readonly digestHour: () => number;
  readonly state: {
    get(key: string): string | null;
    set(key: string, value: string): Promise<void>;
  };
  readonly postToControlChannel: (text: string) => Promise<boolean>;
  readonly controlUrl: () => string;
  readonly now: () => number;
  readonly isQuietHours: (nowMs: number) => boolean;
  readonly log: { info(message: string): void; warn(message: string): void };
}

export function createMorningDigestRunner(ports: MorningDigestRunnerPorts) {
  let loop: SupervisedIntervalHandle | null = null;
  let active: Promise<MorningDigestTickResult> | null = null;
  let stopped = false;
  let sentDateToSave: string | null = null;

  async function saveSentDate(dateKey: string): Promise<boolean> {
    try {
      await ports.state.set(MORNING_DIGEST_LAST_SENT_DATE_KEY, dateKey);
      sentDateToSave = null;
      return true;
    } catch {
      ports.log.warn(`morning digest sent date could not be saved date=${dateKey}`);
      return false;
    }
  }

  async function runTick(): Promise<MorningDigestTickResult> {
    const unsavedDate = sentDateToSave;
    if (unsavedDate !== null && !await saveSentDate(unsavedDate)) {
      return { kind: "failed", dateKey: unsavedDate, reason: "store_error" };
    }
    const nowMs = ports.now();
    const todayKey = formatLocalDateKey(nowMs);
    const digestHour = normalizeMorningDigestHour(ports.digestHour());
    let lastSentDate: string | null;
    try {
      lastSentDate = ports.state.get(MORNING_DIGEST_LAST_SENT_DATE_KEY);
    } catch {
      ports.log.warn("morning digest sent date could not be read");
      return { kind: "failed", dateKey: todayKey, reason: "store_error" };
    }

    const decide = (time: number, pendingCount: number) => decideMorningDigest({
      nowMs: time, digestHour, pendingCount, lastSentDate, quiet: ports.isQuietHours(time),
    });
    const early = decide(nowMs, 0);
    if (early.kind === "skip" && early.reason !== "no_proposals") return early;
    if (stopped) return { kind: "skip", reason: "stopped" };

    let pending: Awaited<ReturnType<MorningDigestRunnerPorts["readPending"]>>;
    try {
      await ports.expirePending(nowMs);
      if (stopped) return { kind: "skip", reason: "stopped" };
      pending = await ports.readPending(ports.now(), MORNING_DIGEST_MAX_ITEMS_PER_KIND);
    } catch {
      ports.log.warn("morning digest proposal read failed");
      return { kind: "failed", dateKey: todayKey, reason: "store_error" };
    }

    if (stopped) return { kind: "skip", reason: "stopped" };
    const count = Object.values(pending.counts).reduce((sum, value) => sum + (value ?? 0), 0);
    const decision = decide(ports.now(), count);
    if (decision.kind === "skip") return decision;

    const { dateKey } = decision;
    const text = renderMorningDigest({ ...pending, dateKey, controlUrl: ports.controlUrl() });
    let posted: boolean;
    try {
      posted = await ports.postToControlChannel(text);
    } catch {
      ports.log.warn(`morning digest post failed date=${dateKey}`);
      return { kind: "failed", dateKey, reason: "post_failed" };
    }
    if (!posted) return { kind: "failed", dateKey, reason: "post_failed" };

    sentDateToSave = dateKey;
    if (!await saveSentDate(dateKey)) return { kind: "failed", dateKey, reason: "store_error" };
    ports.log.info(`morning digest sent date=${dateKey} count=${count}`);
    return { kind: "sent", dateKey, count };
  }

  async function tick(): Promise<MorningDigestTickResult> {
    if (stopped) return { kind: "skip", reason: "stopped" };
    if (active) return { kind: "skip", reason: "in_flight" };
    active = runTick();
    try {
      return await active;
    } finally {
      active = null;
    }
  }

  return {
    tick,
    start(intervalMs = MORNING_DIGEST_TICK_MS): void {
      loop?.stop();
      stopped = false;
      loop = startSupervisedInterval("morning-digest", tick, {
        intervalMs,
        log: { warn: (message) => ports.log.warn(message) },
      });
    },
    async stop(): Promise<void> {
      stopped = true;
      loop?.stop();
      loop = null;
      await active;
      if (sentDateToSave !== null) await saveSentDate(sentDateToSave);
    },
  };
}

export type MorningDigestRunner = ReturnType<typeof createMorningDigestRunner>;
