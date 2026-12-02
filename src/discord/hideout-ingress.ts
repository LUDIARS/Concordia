import type { Channel } from "discord.js";
import { hideoutRequestId } from "../consultation/hideout/channel-name.js";
import type { HideoutRepo } from "../db/hideout-repo.js";

/** Reject both the room and its threads before reading message content. */
export function isHideoutChannel(
  store: Pick<HideoutRepo, "isChannel">,
  guildId: string | null,
  channel: Channel | null,
): boolean {
  if (!guildId || !channel) return false;
  const room = channel.isThread() ? channel.parent : channel;
  const id = room?.id ?? (channel.isThread() ? channel.parentId : null);
  const name = room && "name" in room ? room.name : null;
  return id !== null && store.isChannel(guildId, id, name ? hideoutRequestId(name) : null);
}
