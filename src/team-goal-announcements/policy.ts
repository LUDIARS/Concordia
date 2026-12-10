import { selectAssignableRole, type AssignmentRole } from "../team-role-assignments/policy.js";
import { contract } from './ontime-runtime.js'; /* augur-inject:import:a41feed2 */
import augurContract_76d0eb2a from './target.contract.js'; /* augur-inject:contract-predicate:f04cfd3e */
import augurContract_e755ff07 from './message.contract.js'; /* augur-inject:contract-predicate:8e223166 */
import augurContract_0dacd956 from './delivery.contract.js'; /* augur-inject:contract-predicate:a501e8f5 */

export interface GoalTeam {
  subsidiaryId: string | null;
  categoryId: string | null;
  goalChannelId: string | null;
  exclusive: boolean;
  roleNames: readonly string[];
  otherRoleNames: readonly string[];
}

export interface GoalRequestTarget {
  subsidiaryId: string | null;
  guildId: string;
  channelId: string;
  roleId: string;
}

export interface GoalChannel {
  id: string;
  guildId: string;
  categoryId: string | null;
}

export function resolveGoalTarget(team: GoalTeam, request: GoalRequestTarget, channel: GoalChannel,
  roles: readonly AssignmentRole[]): { roleId: string } | { error: "goal_channel_mismatch" | "team_role_mismatch" } {
  if (team.subsidiaryId !== request.subsidiaryId || !team.categoryId || !team.exclusive
    || team.goalChannelId !== request.channelId || channel.id !== request.channelId
    || channel.guildId !== request.guildId || channel.categoryId !== team.categoryId) {
    return { error: "goal_channel_mismatch" };
  }
  const role = roles.find(item => item.id === request.roleId);
  if (!role || role.id === request.guildId || team.otherRoleNames.includes(role.name)) {
    return { error: "team_role_mismatch" };
  }
  const selected = selectAssignableRole(role.name, team.roleNames, roles);
  return "roleId" in selected ? selected : { error: "team_role_mismatch" };
}
// @ts-expect-error augur-inject
resolveGoalTarget = contract(resolveGoalTarget, { ...augurContract_76d0eb2a, contractId: 'team-goal-C-911', mode: 'observe', sample: 1, where: 'src/team-goal-announcements/policy.ts:25', rule: 'contract-wrap', id: '76d0eb2a' }); /* augur-inject:contract-wrap:76d0eb2a */

export interface GoalMessage {
  content: string;
  allowedMentions: { parse: []; roles: [string]; users: []; repliedUser: false };
  nonce: string;
  enforceNonce: true;
}

export function goalMessage(roleId: string, body: string, nonce: string): GoalMessage | null {
  const content = body.trim();
  if (!content || content.length > 1900 || /<@|@everyone|@here/i.test(content)) return null;
  return {
    content: `<@&${roleId}>\n${content}`,
    allowedMentions: { parse: [], roles: [roleId], users: [], repliedUser: false },
    nonce,
    enforceNonce: true,
  };
}
// @ts-expect-error augur-inject
goalMessage = contract(goalMessage, { ...augurContract_e755ff07, contractId: 'team-goal-C-912', mode: 'observe', sample: 1, where: 'src/team-goal-announcements/policy.ts:47', rule: 'contract-wrap', id: 'e755ff07' }); /* augur-inject:contract-wrap:e755ff07 */

export interface GoalReceipt {
  fingerprint: string;
  messageId: string | null;
}

type DeliveryDecision = { status: "send" | "conflict" | "unknown" }
  | { status: "already_sent"; messageId: string };

export function deliveryDecision(receipt: GoalReceipt | null, fingerprint: string): DeliveryDecision {
  if (!receipt) return { status: "send" };
  if (receipt.fingerprint !== fingerprint) return { status: "conflict" };
  if (!receipt.messageId) return { status: "unknown" };
  return { status: "already_sent", messageId: receipt.messageId };
}
// @ts-expect-error augur-inject
deliveryDecision = contract(deliveryDecision, { ...augurContract_0dacd956, contractId: 'team-goal-C-913', mode: 'observe', sample: 1, where: 'src/team-goal-announcements/policy.ts:66', rule: 'contract-wrap', id: '0dacd956' }); /* augur-inject:contract-wrap:0dacd956 */
