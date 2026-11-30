import { discussionDay } from "./daily-window.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:92f5bb9a */
import augurContract_bd1ec4b5 from './repost-day.contract.js'; /* augur-inject:contract-predicate:9e215fdb */

export function discussionRepostDay(value: string): string {
  const time = Date.parse(value);
  if (!/^\d{4}-\d{2}-\d{2}$/.test(value) || !Number.isFinite(time)
    || new Date(time).toISOString().slice(0, 10) !== value) {
    throw new Error("対象日は実在する日付を YYYY-MM-DD で指定してください");
  }
  return value;
}

export function matchesDiscussionRepostDay(through: string, day: string): boolean {
  if (!/^[1-9]\d{0,19}$/.test(through)) return false;
  const snowflake = BigInt(through);
  if (snowflake >= 2n ** 64n) return false;
  const timestamp = Number((snowflake >> 22n) + 1_420_070_400_000n);
  return discussionDay(timestamp).date === day;
}
// @ts-expect-error augur-inject
matchesDiscussionRepostDay = contract(matchesDiscussionRepostDay, { ...augurContract_bd1ec4b5, contractId: 'team-discussion-repost-C-212', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/repost-day.ts:12', rule: 'contract-wrap', id: 'bd1ec4b5' }); /* augur-inject:contract-wrap:bd1ec4b5 */
