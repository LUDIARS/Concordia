/**
 * 停止判定の材料を、 保存済みの発言と配達記録から読む (読み取り専用)。
 *
 * 配達を期待する発言の条件 (spec/feature/discord-relay-health.md CC-RLYH-03):
 * Discord の面が有効な有効セッションの、 最終回答で、 中継してよいもの。
 *
 * @implements CC-RLYH-02
 * @implements CC-RLYH-03
 */

import type Database from "better-sqlite3";
import { isFinalAnswerMessage } from "../../platform/relay-output-filter.js";
import { isRelayableCanonicalMessage } from "../../platform/session-message-relay.js";
import type { SessionMessagePayload } from "../../shared/session-message-types.js";
import type { ExpectedRelayMessage } from "./stall-policy.js";

export interface RelayBoundSession {
  sessionId: string;
  channelId: string;
}

export interface RelayStallRepo {
  /** Discord の面が有効で、 セッションも有効なもの。 */
  listBoundSessions(): RelayBoundSession[];
  /** `sinceSec` 以降の、 配達を期待する発言と配達記録。 */
  expectedMessages(sessionId: string, sinceSec: number): ExpectedRelayMessage[];
  /** このセッションで最後に Discord へ配達された発言の時刻。 */
  lastDeliveredTs(sessionId: string): number | null;
}

const EXPECTED_SCAN_LIMIT = 200;

interface MessageRow {
  id: number;
  ts: number;
  author_type: SessionMessagePayload["author_type"];
  author_platform: string | null;
  content: string;
  metadata: string | null;
  delivered_ts: number | null;
}

function readMetadata(raw: string | null): Record<string, unknown> | null {
  if (!raw) return null;
  try {
    const parsed: unknown = JSON.parse(raw);
    return parsed && typeof parsed === "object" && !Array.isArray(parsed) ? parsed as Record<string, unknown> : null;
  } catch {
    // 壊れた metadata の行は最終回答と判定できない。 期待する発言に数えない。
    return null;
  }
}

export function makeRelayStallRepo(db: Database.Database): RelayStallRepo {
  const bound = db.prepare(
    `SELECT sc.session_id AS sessionId, sc.channel_id AS channelId
       FROM discord_session_channels sc
       JOIN sessions s ON s.id = sc.session_id
      WHERE sc.status = 'active' AND s.status = 'active'`,
  );
  const messages = db.prepare(
    `SELECT m.id, m.ts, m.author_type, m.author_platform, m.content, m.metadata,
            d.ts AS delivered_ts
       FROM session_messages m
       LEFT JOIN session_message_delivery d ON d.message_id = m.id AND d.platform = 'discord'
      WHERE m.session_id = ? AND m.author_type = 'assistant' AND m.ts >= ?
      ORDER BY m.id DESC LIMIT ${EXPECTED_SCAN_LIMIT}`,
  );
  const lastDelivered = db.prepare(
    `SELECT MAX(d.ts) AS ts
       FROM session_message_delivery d
       JOIN session_messages m ON m.id = d.message_id
      WHERE m.session_id = ? AND d.platform = 'discord'`,
  );
  return {
    listBoundSessions: () => bound.all() as RelayBoundSession[],
    expectedMessages(sessionId, sinceSec) {
      const rows = messages.all(sessionId, sinceSec) as MessageRow[];
      const expected: ExpectedRelayMessage[] = [];
      for (const row of rows) {
        const metadata = readMetadata(row.metadata);
        const message = {
          id: row.id,
          author_type: row.author_type,
          author_platform: row.author_platform,
          content: row.content,
          metadata,
        } as SessionMessagePayload;
        if (!isFinalAnswerMessage(message)) continue;
        if (!isRelayableCanonicalMessage(message, { platform: "discord", relayedUserOrigins: [], hideThinking: false })) continue;
        expected.push({ id: row.id, ts: row.ts, deliveredTs: row.delivered_ts });
      }
      return expected;
    },
    lastDeliveredTs(sessionId) {
      const row = lastDelivered.get(sessionId) as { ts: number | null } | undefined;
      return row?.ts ?? null;
    },
  };
}
