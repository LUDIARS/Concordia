/**
 * 親のセッションの記録に、委託 run の終わりの知らせ (`delegation:<run>:status` の inject) が届いているか。
 * 管制の片付け (reaper) と分類 (patrol) が「依頼が終わった根拠」として読む。
 */
import { dialectOf } from "./port/dialect.js";
import { queryOne } from "./port/db-port.js";
import type { DbQueryable } from "./port/types.js";

export async function parentReceivedRunTerminal(db: DbQueryable, parentSessionId: string, runId: string): Promise<boolean> {
  const row = await queryOne<{ found: number }>(
    db,
    `SELECT 1 AS found FROM session_events WHERE session_id = ? AND kind = 'inject' AND ${dialectOf(db).jsonText("payload", "$.source")} = ? LIMIT 1`,
    [parentSessionId, `delegation:${runId}:status`],
  );
  return row !== null;
}
