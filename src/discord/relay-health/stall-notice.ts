/**
 * 停止の通知の文面と、 同じ停止を繰り返し通知しない記録 (spec/feature/discord-relay-health.md CC-RLYH-05)。
 *
 * 文面はセッションの短縮 ID・未配達の件数・経過時間・理由の分類だけで、 発言の本文は含めない。
 *
 * @implements CC-RLYH-05
 */

import type { RelaySessionHealth } from "./stall-snapshot.js";

/** 同じ停止の通知を試す回数の上限 (投稿が続けて失敗したときに連打しない)。 */
export const STALL_NOTICE_MAX_ATTEMPTS = 3;
/** 1 通に載せるセッション数の上限。 溢れた分は件数だけ示す。 */
export const STALL_NOTICE_MAX_LINES = 10;

export interface StallNoticeLedger {
  /** 今回通知すべきセッション。 停止でなくなったものの記録はここで消す。 */
  select(stalledSessionIds: readonly string[]): string[];
  succeeded(sessionIds: readonly string[]): void;
  failed(sessionIds: readonly string[]): void;
}

interface LedgerEntry {
  notified: boolean;
  attempts: number;
}

export function createStallNoticeLedger(maxAttempts = STALL_NOTICE_MAX_ATTEMPTS): StallNoticeLedger {
  const entries = new Map<string, LedgerEntry>();
  return {
    select(stalledSessionIds) {
      const stalled = new Set(stalledSessionIds);
      for (const id of [...entries.keys()]) {
        if (!stalled.has(id)) entries.delete(id);
      }
      return stalledSessionIds.filter((id) => {
        const entry = entries.get(id);
        return !entry || (!entry.notified && entry.attempts < maxAttempts);
      });
    },
    succeeded(sessionIds) {
      for (const id of sessionIds) {
        const entry = entries.get(id) ?? { notified: false, attempts: 0 };
        entries.set(id, { notified: true, attempts: entry.attempts + 1 });
      }
    },
    failed(sessionIds) {
      for (const id of sessionIds) {
        const entry = entries.get(id) ?? { notified: false, attempts: 0 };
        entries.set(id, { notified: false, attempts: entry.attempts + 1 });
      }
    },
  };
}

function shortId(sessionId: string): string {
  return sessionId.replace(/^lictor-/, "").slice(0, 8);
}

export function formatStallNotice(sessions: readonly RelaySessionHealth[], nowSec: number): string {
  const lines = sessions.slice(0, STALL_NOTICE_MAX_LINES).map((session) => {
    const minutes = session.oldestUndeliveredTs === null
      ? 0
      : Math.max(0, Math.floor((nowSec - session.oldestUndeliveredTs) / 60));
    return `- <#${session.channelId}> (${shortId(session.sessionId)}): 未配達 ${session.undelivered} 件、最古は ${minutes} 分前。理由の分類: ${session.likelyReasons.join(", ")}`;
  });
  const rest = sessions.length - lines.length;
  return [
    `⚠️ Discord への配達が止まっています (${sessions.length} 件)`,
    ...lines,
    ...(rest > 0 ? [`- ほか ${rest} 件`] : []),
    "確認: GET /v1/discord/relay-health",
  ].join("\n");
}
