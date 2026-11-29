import { contract } from './ontime-runtime.js'; /* augur-inject:import:c03fb537 */
import augurContract_2dd5321c from './daily-window.contract.js'; /* augur-inject:contract-predicate:ee3ab1da */
const DAY_MS = 86_400_000;
// JST 04:00 is 19:00 UTC on the preceding calendar day.
const DAY_SHIFT_MS = 5 * 60 * 60 * 1000;

export interface DiscussionDay {
  date: string;
  start: number;
  end: number;
}

export function discussionDay(postedAt: number): DiscussionDay {
  const calendarMidnight = Math.floor((postedAt + DAY_SHIFT_MS) / DAY_MS) * DAY_MS;
  const start = calendarMidnight - DAY_SHIFT_MS;
  return { date: new Date(calendarMidnight).toISOString().slice(0, 10), start, end: start + DAY_MS };
}
// @ts-expect-error augur-inject
discussionDay = contract(discussionDay, { ...augurContract_2dd5321c, contractId: 'team-discussion-daily-C-211', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/daily-window.ts:11', rule: 'contract-wrap', id: '2dd5321c' }); /* augur-inject:contract-wrap:2dd5321c */
