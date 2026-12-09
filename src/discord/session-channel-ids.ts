/**
 * セッション中継に割り当て済みのチャンネル・スレッドの ID の写し (spec/design/db-port.md §11)。
 *
 * Discord の受信の振り分け (`handlesMessage`) は同期で決めるので、 discord_session_channels を
 * 決まった間隔で読み直した写しから答える。 写しは古くなりうるので、 実際に中継する前には
 * 呼ぶ側が DB で確かめ直す (chat-relay-surface.ts の confirmSessionRelayChannel)。
 *
 * SRP: ID の写しの保持と読み直しだけ。 読み直しが走っている間の次の読み直しは飛ばす。
 */

import type { DiscordSessionChannelsRepo } from "../db/discord-repo.js";

export interface SessionChannelIdSnapshot {
  has(channelId: string): boolean;
  refresh(): Promise<void>;
}

export function createSessionChannelIdSnapshot(
  repo: Pick<DiscordSessionChannelsRepo, "listChannelIds">,
  log: { warn: (message: string) => void },
): SessionChannelIdSnapshot {
  let ids = new Set<string>();
  let running: Promise<void> | null = null;
  return {
    has: (channelId) => ids.has(channelId),
    refresh() {
      running ??= (async () => {
        try {
          ids = new Set(await repo.listChannelIds());
        } catch (error) {
          log.warn(`session channel ids refresh failed: ${(error as Error).message}`);
        } finally {
          running = null;
        }
      })();
      return running;
    },
  };
}
