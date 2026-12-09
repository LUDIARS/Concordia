/**
 * チャットの発言を 1 件書く、 非同期の DB の口の版 (spec/design/db-port.md)。
 *
 * 巡回チャットは発言の書き込みと実行台帳の更新を 1 つのトランザクションで行う (rule-runs-repo.ts の
 * commitChat)。 そのトランザクションの中で使えるよう、 口 (またはトランザクションの口) を受け取る。
 * チャットの repo (`ChatRepo`) 全体を口へ移すのは C-4 の範囲で、 それまで同じ SQL の同期の版と並ぶ。
 *
 * SRP: chat_messages への 1 件の追加だけ。
 */

import type { ChatChannel, ChatMessageRow } from "./chat-repo.js";
import type { DbQueryable } from "./port/types.js";

export interface ChatMessageInsert {
  channel: ChatChannel;
  session_id: string | null;
  author_label: string;
  text: string;
  in_reply_to: number | null;
  is_actionable: boolean;
  metadata?: string | null;
}

export async function insertChatMessage(db: DbQueryable, input: ChatMessageInsert, nowSec = Math.floor(Date.now() / 1000)): Promise<ChatMessageRow> {
  const rows = await db.query<ChatMessageRow>(
    `INSERT INTO chat_messages(channel, session_id, author_label, ts, text, in_reply_to, is_actionable, metadata)
     VALUES (?, ?, ?, ?, ?, ?, ?, ?)
     RETURNING *`,
    [
      input.channel,
      input.session_id,
      input.author_label,
      nowSec,
      input.text,
      input.in_reply_to,
      input.is_actionable ? 1 : 0,
      input.metadata ?? null,
    ],
  );
  const row = rows[0];
  if (!row) throw new Error("chat message insert returned no row");
  return row;
}
