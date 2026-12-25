import { dialectOf } from "../db/port/dialect.js";
import { queryOne } from "../db/port/db-port.js";
import type { DbQueryable } from "../db/port/types.js";
import { ChannelType, type Message } from "discord.js";
import { acceptsDiscussionPost } from "../team-discussion-conversation/policy.js";
import { describeMessageAttachments } from "./message-attachments.js";
import { DISCUSSIONS } from "../team-channel-layout/surface-names.js";

export { DISCUSSIONS };

/** Resolve an actual provisioned surface. Category membership alone never authorizes collection. */
export async function discussionOwner(db: DbQueryable, channel: string, category: string | null): Promise<string | null> {
  const row = await queryOne<{ team_id: string; surface: string }>(db, `SELECT s.team_id, s.surface FROM team_surfaces s JOIN teams t ON t.id=s.team_id
    WHERE s.channel_id=? AND t.discord_category_id=?`, [channel, category]);
  return row && DISCUSSIONS.some(name => name === row.surface) ? row.team_id : null;
}

function discussionSurface(message: Message) {
  if (!message.inGuild() || message.channel.type === ChannelType.PrivateThread) return null;
  const channel = message.channel;
  return channel.isThread() ? channel.parent : channel;
}

const isHumanPost = (message: Message): boolean => !(message.author.bot || message.webhookId || message.system);

export async function humanDiscussionOwner(db: DbQueryable, message: Message): Promise<string | null> {
  const surface = isHumanPost(message) ? discussionSurface(message) : null;
  return surface ? await discussionOwner(db, surface.id, surface.parentId) : null;
}

/**
 * セクションチャンネルの投稿を記録する。 画像・添付だけの投稿も捨てない (2026-11-26 neco 指示
 * 「画像だけの投稿を無視しないようにして」)。 添付は情報 (id・名前・種類・サイズ) だけを持ち、
 * 実物は取り込み時に投稿を取り直して保存する (CDN の URL は期限付きのため)。
 */
export async function collectTeamMessage(db: DbQueryable, ownsTeam: (id: string) => boolean, message: Message): Promise<boolean> {
  if (!message.inGuild()) return false;
  const channel = message.channel;
  const human = isHumanPost(message);
  const publicChannel = channel.type !== ChannelType.PrivateThread;
  const surface = discussionSurface(message);
  const team = human && publicChannel && surface ? await discussionOwner(db, surface.id, surface.parentId) : null;
  const attachments = describeMessageAttachments(message.attachments?.values() ?? []);
  const hasContent = !!message.content || attachments.length > 0;
  const eligible = acceptsDiscussionPost({ human, publicChannel, ownedSurface: !!team && ownsTeam(team), hasContent });
  if (!eligible || !team || !surface) return false;
  await db.exec(`INSERT INTO team_discussion_messages(
    team_id, channel_id, message_id, author_id, content, revision, guild_id, surface_id, created_at, attachments_json)
    VALUES(?,?,?,?,?,?,?,?,?,?) ON CONFLICT(team_id,message_id) DO UPDATE SET
      guild_id=excluded.guild_id,surface_id=excluded.surface_id,created_at=excluded.created_at,
      content=CASE WHEN excluded.revision >= team_discussion_messages.revision THEN excluded.content ELSE team_discussion_messages.content END,
      attachments_json=CASE WHEN excluded.revision >= team_discussion_messages.revision
        THEN excluded.attachments_json ELSE team_discussion_messages.attachments_json END,
      revision=${dialectOf(db).greater("team_discussion_messages.revision", "excluded.revision")}`, [team, channel.id, message.id, message.author.id, message.content ?? "",
    message.editedTimestamp ?? message.createdTimestamp, message.guildId, surface.id, message.createdTimestamp,
    JSON.stringify(attachments)]);
  return true;
}
