/**
 * 終わった session の Discord のチャンネルを ended にする (非同期の口の版)。
 *
 * 委託の run を終わらせる書き込み (DelegationRepo.updateRunStatus) と同じトランザクションで呼ぶため、
 * 口のトランザクションの中の口 (tx) を受け取る (spec/design/db-port.md)。 同期の版は
 * discord-repo.ts の endDiscordSessionChannels (Discord の repo を口へ移すときにこちらへ寄せる)。
 *
 * SRP: discord_session_channels の終了の印だけ。
 */

import type { DbQueryable } from "./port/types.js";

export async function endDiscordSessionChannelsOn(db: DbQueryable, sessionIds: readonly string[]): Promise<void> {
  if (sessionIds.length === 0) return;
  const placeholders = sessionIds.map(() => "?").join(",");
  await db.exec(
    `UPDATE discord_session_channels
        SET status = 'ended', display_state = 'ended'
      WHERE session_id IN (${placeholders})
        AND (status <> 'ended' OR display_state <> 'ended')`,
    sessionIds,
  );
}
