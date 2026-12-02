/**
 * 配達が止まった理由の集計 (プロセス内) と、失敗の警告ログの間引き。
 *
 * 停止の判定そのものは DB の差で決める (stall-policy.ts)。 ここは「なぜ止まったか」を添えるための
 * 補助で、 再起動で消えてよい。 セッション数に上限を持ち、 古いものから捨てる。
 *
 * @implements CC-RLYH-01
 */

import { isFailureDrop, type RelayDropEvent, type RelayDropReason } from "./drop-reasons.js";

const DEFAULT_MAX_SESSIONS = 500;
/** 同じセッションと理由の失敗を警告ログへ出す間隔。 */
export const RELAY_DROP_LOG_INTERVAL_MS = 5 * 60 * 1000;
/** セッションに紐づかない止まり方 (担当違いなど) をまとめるキー。 */
const NO_SESSION_KEY = "(none)";

export interface RelayDropCounts {
  reason: RelayDropReason;
  count: number;
  lastAt: number;
  /** 直近の失敗の要約。 無ければ null。 */
  lastDetail: string | null;
}

export interface RelayDropRecorder {
  /** 記録し、 警告ログに出すべきかを返す。 */
  record(event: RelayDropEvent): { shouldLog: boolean };
  forSession(sessionId: string): RelayDropCounts[];
  /** 全体の集計 (失敗を先に、 件数の多い順)。 */
  totals(): RelayDropCounts[];
}

interface SessionBucket {
  reasons: Map<RelayDropReason, RelayDropCounts>;
}

export function createRelayDropRecorder(
  options: { now?: () => number; maxSessions?: number; logIntervalMs?: number } = {},
): RelayDropRecorder {
  const now = options.now ?? (() => Date.now());
  const maxSessions = options.maxSessions ?? DEFAULT_MAX_SESSIONS;
  const logIntervalMs = options.logIntervalMs ?? RELAY_DROP_LOG_INTERVAL_MS;
  // Map の挿入順を最終更新順に保ち、 溢れたら先頭 (最も古い) を捨てる。
  const buckets = new Map<string, SessionBucket>();
  const lastLogged = new Map<string, number>();

  function touch(key: string): SessionBucket {
    const existing = buckets.get(key);
    if (existing) {
      buckets.delete(key);
      buckets.set(key, existing);
      return existing;
    }
    const created: SessionBucket = { reasons: new Map() };
    buckets.set(key, created);
    while (buckets.size > maxSessions) {
      const oldest = buckets.keys().next().value as string | undefined;
      if (oldest === undefined) break;
      buckets.delete(oldest);
      for (const logKey of [...lastLogged.keys()]) {
        if (logKey.startsWith(`${oldest}\u0000`)) lastLogged.delete(logKey);
      }
    }
    return created;
  }

  function sorted(entries: Iterable<RelayDropCounts>): RelayDropCounts[] {
    return [...entries].sort((a, b) => {
      const failure = Number(isFailureDrop(b.reason)) - Number(isFailureDrop(a.reason));
      return failure !== 0 ? failure : b.count - a.count;
    });
  }

  return {
    record(event) {
      const at = now();
      const key = event.sessionId ?? NO_SESSION_KEY;
      const bucket = touch(key);
      const entry = bucket.reasons.get(event.reason) ?? { reason: event.reason, count: 0, lastAt: at, lastDetail: null };
      entry.count += 1;
      entry.lastAt = at;
      if (event.detail) entry.lastDetail = event.detail;
      bucket.reasons.set(event.reason, entry);
      if (!isFailureDrop(event.reason)) return { shouldLog: false };
      const logKey = `${key}\u0000${event.reason}`;
      const previous = lastLogged.get(logKey);
      if (previous !== undefined && at - previous < logIntervalMs) return { shouldLog: false };
      lastLogged.set(logKey, at);
      return { shouldLog: true };
    },
    forSession(sessionId) {
      return sorted(buckets.get(sessionId)?.reasons.values() ?? []);
    },
    totals() {
      const merged = new Map<RelayDropReason, RelayDropCounts>();
      for (const bucket of buckets.values()) {
        for (const entry of bucket.reasons.values()) {
          const total = merged.get(entry.reason) ?? { reason: entry.reason, count: 0, lastAt: 0, lastDetail: null };
          total.count += entry.count;
          if (entry.lastAt >= total.lastAt) total.lastDetail = entry.lastDetail ?? total.lastDetail;
          total.lastAt = Math.max(total.lastAt, entry.lastAt);
          merged.set(entry.reason, total);
        }
      }
      return sorted(merged.values());
    },
  };
}

/** 本番で共有する 1 つの集計。 egress と API が同じものを見る。 */
export const relayDropRecorder: RelayDropRecorder = createRelayDropRecorder();

/** 止まった理由を集計し、 失敗なら間引いた警告ログを出す。 本文は渡さない。 */
export function reportRelayDrop(
  recorder: RelayDropRecorder,
  log: { warn: (message: string) => void },
  event: RelayDropEvent,
): void {
  const { shouldLog } = recorder.record(event);
  if (!shouldLog) return;
  log.warn(
    `relay-health: delivery dropped reason=${event.reason} path=${event.path} ` +
    `session=${event.sessionId ?? "-"} message_id=${event.messageId ?? "-"}${event.detail ? ` detail=${event.detail}` : ""}`,
  );
}
