import { escapeMarkdown, type APIEmbed } from "discord.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:c9d0991f */
import augurContract_b13f01f9 from './team-discussion-notice.contract.js'; /* augur-inject:contract-predicate:9ab70306 */

export function discussionNoticeEmbed(source: { id: string; guildId: string; name: string }, content: string, day?: string): APIEmbed {
  const close = day ? new Date(Date.parse(day) + 86_400_000) : null;
  const heading = close ? `${day} (〜${close.getUTCMonth() + 1}/${close.getUTCDate()} 04:00)` : "の相談要約";
  return {
    title: `#${escapeMarkdown(source.name)} ${heading}`,
    url: `https://discord.com/channels/${source.guildId}/${source.id}`,
    description: content,
  };
}
// @ts-expect-error augur-inject
discussionNoticeEmbed = contract(discussionNoticeEmbed, { ...augurContract_b13f01f9, contractId: 'team-discussion-notice-C-210', mode: 'observe', sample: 1, where: 'src/discord/team-discussion-notice.ts:3', rule: 'contract-wrap', id: 'b13f01f9' }); /* augur-inject:contract-wrap:b13f01f9 */
