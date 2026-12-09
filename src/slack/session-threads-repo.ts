// slack_session_threads の最小 CRUD。
// session_id ↔ (channel_id, thread_ts) を保持し、egress は thread に投稿、
// ingress は thread 返信 → session 逆引きに使う。schema.ts が table の正本。

import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";

const nowSec = (): number => Math.floor(Date.now() / 1000);

export type SlackThreadStatus = "active" | "ended";

export interface SlackSessionThreadRow {
  session_id: string;
  channel_id: string;
  thread_ts: string;
  status: SlackThreadStatus;
  ts: number;
}

export interface SlackSessionThreadsRepo {
  findBySessionId(sessionId: string): Promise<SlackSessionThreadRow | null>;
  findByThreadTs(channelId: string, threadTs: string): Promise<SlackSessionThreadRow | null>;
  upsert(input: { session_id: string; channel_id: string; thread_ts: string; status?: SlackThreadStatus }): Promise<void>;
  setStatus(sessionId: string, status: SlackThreadStatus): Promise<void>;
}

export function makeSlackSessionThreadsRepo(db: DbQueryable): SlackSessionThreadsRepo {
  return {
    async findBySessionId(sessionId) {
      return await queryOne<SlackSessionThreadRow>(db, "SELECT * FROM slack_session_threads WHERE session_id = ?", [sessionId]);
    },
    async findByThreadTs(channelId, threadTs) {
      return await queryOne<SlackSessionThreadRow>(db,
        "SELECT * FROM slack_session_threads WHERE channel_id = ? AND thread_ts = ?", [channelId, threadTs]);
    },
    async upsert(input) {
      await db.exec(
        `INSERT INTO slack_session_threads (session_id, channel_id, thread_ts, status, ts)
         VALUES (?, ?, ?, ?, ?)
         ON CONFLICT(session_id) DO UPDATE SET
           channel_id = excluded.channel_id,
           thread_ts  = excluded.thread_ts,
           status     = excluded.status`,
        [input.session_id, input.channel_id, input.thread_ts, input.status ?? "active", nowSec()],
      );
    },
    async setStatus(sessionId, status) {
      await db.exec("UPDATE slack_session_threads SET status = ? WHERE session_id = ?", [status, sessionId]);
    },
  };
}
