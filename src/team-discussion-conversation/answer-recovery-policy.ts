import { contract } from './ontime-runtime.js'; /* augur-inject:import:6ffa3330 */
import augurContract_125b9486 from './answer-recovery-policy.contract.ts'; /* augur-inject:contract-predicate:d7d0fdd9 */
const REPLY_RECOVERY_WINDOW_MS = 24 * 60 * 60 * 1_000;

export function isRecentDiscussionPost(postedAt: number, now: number): boolean {
  return postedAt <= now && postedAt >= now - REPLY_RECOVERY_WINDOW_MS;
}
// @ts-expect-error augur-inject
isRecentDiscussionPost = contract(isRecentDiscussionPost, { ...augurContract_125b9486, contractId: 'team-discussion-answer-C-631', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/answer-recovery-policy.ts:3', rule: 'contract-wrap', id: '125b9486' }); /* augur-inject:contract-wrap:125b9486 */
