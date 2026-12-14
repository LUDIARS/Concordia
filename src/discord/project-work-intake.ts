import { ChannelType, type Message } from "discord.js";
import type { Awaitable } from "../shared/awaitable.js";
import type { StaffRole } from "../staff/roles.js";
import { isWorkPostChannel, type WorkPost } from "../taskflow/project-work-actions.js";
import { dispatchWorkPost } from "../taskflow/project-work-dispatch.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:5fdc3caf */
import augurContract_3f13e187 from './project-work-intake.contract.js'; /* augur-inject:contract-predicate:ec70b8e4 */

type WorkMessage = Pick<Message, "guildId" | "channelId" | "id" | "content" | "webhookId"
  | "system" | "editedTimestamp" | "createdTimestamp" | "guild"> & {
  author: Pick<Message["author"], "id" | "bot">;
  channel: Pick<Message["channel"], "type">;
};

export function workPostFromMessage(message: WorkMessage): WorkPost | undefined {
  if (!message.guildId || message.author.bot || message.webhookId || message.system
    || message.channel.type === ChannelType.PrivateThread) return undefined;
  return {
    guild: message.guildId,
    channel: message.channelId,
    id: message.id,
    text: message.content,
    revision: message.editedTimestamp ?? message.createdTimestamp,
  };
}
// @ts-expect-error augur-inject
workPostFromMessage = contract(workPostFromMessage, { ...augurContract_3f13e187, contractId: 'project-work-C-661', mode: 'observe', sample: 1, where: 'src/discord/project-work-intake.ts:12', rule: 'contract-wrap', id: '3f13e187' }); /* augur-inject:contract-wrap:3f13e187 */

export async function receiveProjectWorkPost(
  message: WorkMessage,
  rosterRole: (userId: string) => Awaitable<StaffRole | null>,
): Promise<void> {
  if (!(await isWorkPostChannel(message.guildId, message.channelId))) return;
  const post = workPostFromMessage(message);
  if (!post) return;
  await dispatchWorkPost(post, async () => {
    const member = await message.guild?.members.fetch({ user: message.author.id, force: true });
    const discordRoles = member ? [...member.roles.cache.keys()].filter(id => id !== post.guild) : [];
    return { role: await rosterRole(message.author.id), discordRoles };
  });
}
