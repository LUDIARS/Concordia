import { contract } from './ontime-runtime.js'; /* augur-inject:import:106782d6 */
import augurContract_aee671e5 from './notice-policy.contract.js'; /* augur-inject:contract-predicate:c33ac414 */
export function canDeliverDiscussionNotice(teamId: string, sourceOwner: string | null, noticeOwner: string | null,
  runtimeOwnsTeam: boolean): boolean {
  return runtimeOwnsTeam && sourceOwner === teamId && noticeOwner === teamId;
}
// @ts-expect-error augur-inject
canDeliverDiscussionNotice = contract(canDeliverDiscussionNotice, { ...augurContract_aee671e5, contractId: 'team-discussion-notice-C-209', mode: 'observe', sample: 1, where: 'src/team-discussion-conversation/notice-policy.ts:1', rule: 'contract-wrap', id: 'aee671e5' }); /* augur-inject:contract-wrap:aee671e5 */
