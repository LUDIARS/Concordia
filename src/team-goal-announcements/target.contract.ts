import type { AssignmentRole } from "../team-role-assignments/policy.js";
import type { GoalChannel, GoalRequestTarget, GoalTeam, resolveGoalTarget } from "./policy.js";

export default {
  post(result: ReturnType<typeof resolveGoalTarget>, team: GoalTeam, request: GoalRequestTarget,
    channel: GoalChannel, roles: readonly AssignmentRole[]): boolean {
    const role = roles.find(item => item.id === request.roleId);
    const matches = role && roles.filter(item => item.name === role.name);
    const valid = role && matches?.length === 1 && !role.managed && role.permissions === 0n
      && !role.mentionable && !role.hoist && role.id !== request.guildId
      && team.roleNames.includes(role.name) && !team.otherRoleNames.includes(role.name)
      && team.subsidiaryId === request.subsidiaryId && team.categoryId !== null
      && team.goalChannelId === request.channelId && team.exclusive
      && channel.id === request.channelId && channel.guildId === request.guildId
      && channel.categoryId === team.categoryId;
    return valid ? "roleId" in result && result.roleId === role.id : "error" in result;
  },
};
