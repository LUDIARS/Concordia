import { contract } from './ontime-runtime.js'; /* augur-inject:import:1bfbd145 */
import augurContract_9b21449a from './role-selection.contract.js'; /* augur-inject:contract-predicate:d7c4ca2b */
import augurContract_6aec9673 from './member-change.contract.js'; /* augur-inject:contract-predicate:6dfb3430 */
import augurContract_ec842752 from './guild-permission.contract.js'; /* augur-inject:contract-predicate:092a23cd */

export interface RoleSafety {
  managed: boolean;
  permissions: bigint;
  mentionable: boolean;
  hoist: boolean;
}

export interface AssignmentRole extends RoleSafety {
  id: string;
  name: string;
}

export function isSafeTeamRole(role: RoleSafety): boolean {
  return !role.managed && role.permissions === 0n && !role.mentionable && !role.hoist;
}

export type RoleSelectionError = "role_not_configured" | "role_not_found" | "role_name_ambiguous" | "unsafe_role";

export function selectAssignableRole(roleName: string, allowed: readonly string[], roles: readonly AssignmentRole[]):
  { roleId: string } | { error: RoleSelectionError } {
  if (!allowed.includes(roleName)) return { error: "role_not_configured" };
  const matches = roles.filter(role => role.name === roleName);
  const role = matches[0];
  if (!role) return { error: "role_not_found" };
  if (matches.length > 1) return { error: "role_name_ambiguous" };
  if (!isSafeTeamRole(role)) return { error: "unsafe_role" };
  return { roleId: role.id };
}
// @ts-expect-error augur-inject
selectAssignableRole = contract(selectAssignableRole, { ...augurContract_9b21449a, contractId: 'team-roles-C-621', mode: 'observe', sample: 1, where: 'src/team-role-assignments/policy.ts:19', rule: 'contract-wrap', id: '9b21449a' }); /* augur-inject:contract-wrap:9b21449a */

export type RoleAssignmentAction = "add" | "remove";
export type MemberChangeStatus = "added" | "already_has" | "removed" | "not_has";

export function decideMemberChange(action: RoleAssignmentAction, hasRole: boolean, dryRun: boolean): {
  status: MemberChangeStatus;
  mutate: boolean;
} {
  if (action === "add") return hasRole ? { status: "already_has", mutate: false } : { status: "added", mutate: !dryRun };
  return hasRole ? { status: "removed", mutate: !dryRun } : { status: "not_has", mutate: false };
}
// @ts-expect-error augur-inject
decideMemberChange = contract(decideMemberChange, { ...augurContract_6aec9673, contractId: 'team-roles-C-622', mode: 'observe', sample: 1, where: 'src/team-role-assignments/policy.ts:33', rule: 'contract-wrap', id: '6aec9673' }); /* augur-inject:contract-wrap:6aec9673 */

export function canAssignTeamRoleInGuild(runtimeGuildId: string, interactionGuildId: string | null, manageRoles: boolean): boolean {
  return runtimeGuildId === interactionGuildId && manageRoles;
}
// @ts-expect-error augur-inject
canAssignTeamRoleInGuild = contract(canAssignTeamRoleInGuild, { ...augurContract_ec842752, contractId: 'team-roles-C-623', mode: 'observe', sample: 1, where: 'src/team-role-assignments/policy.ts:41', rule: 'contract-wrap', id: 'ec842752' }); /* augur-inject:contract-wrap:ec842752 */
