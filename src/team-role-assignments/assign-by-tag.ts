import type { AssignTeamRole, AssignmentError, TeamRoleSettings } from "./assign.js";
import type { Awaitable } from "../shared/awaitable.js";
import { matchMemberTag, type MemberNames } from "./member-tags.js";
import { summarizeTagAssignment, type TagAssignmentSummary } from "./tag-assignment-summary.js";

type MembersUnavailable = {
  error: "members_unavailable";
  reason: "guild_unavailable" | "permission_or_intent" | "discord_request_failed";
};
export type TeamRoleMemberList = { guildId: string; members: readonly (MemberNames & { id: string })[] } | MembersUnavailable;
export type ListTeamRoleMembers = (subsidiaryId: string | null) => Promise<TeamRoleMemberList>;

interface AssignByTagInput {
  teamId: string;
  actor: { source: "http"; id: string };
  request: { role_name: string; action: "add"; reason: string; dry_run?: boolean };
}
export type AssignTeamRoleByTag = (input: AssignByTagInput) => Promise<
  TagAssignmentSummary | { error: AssignmentError } | MembersUnavailable
>;

export function createAssignTeamRoleByTag(ports: {
  findTeam(teamId: string): Awaitable<TeamRoleSettings | null>;
  listMembers: ListTeamRoleMembers;
  assign: AssignTeamRole;
}): AssignTeamRoleByTag {
  return async ({ teamId, actor, request }) => {
    const team = await ports.findTeam(teamId);
    if (!team) return { error: "team_not_found" };
    if (!team.roleNames.includes(request.role_name)) return { error: "role_not_configured" };
    const tags = team.memberTags ?? {};
    const expectedTags = JSON.stringify(tags);
    const list = await ports.listMembers(team.subsidiaryId);
    if ("error" in list) return list;

    const matched = new Set<string>();
    const ambiguous = new Set<string>();
    for (const member of list.members) {
      const match = matchMemberTag(member, tags, request.role_name);
      if (match === "matched") matched.add(member.id);
      if (match === "ambiguous") ambiguous.add(member.id);
    }
    for (const id of ambiguous) matched.delete(id);

    const result = await ports.assign({
      teamId, actor,
      request: { role_name: request.role_name, action: request.action, dry_run: request.dry_run, discord_user_ids: [...matched] },
      selectionGuard: {
        guildId: list.guildId,
        isCurrent: current => current.subsidiaryId === team.subsidiaryId &&
          JSON.stringify(current.memberTags ?? {}) === expectedTags,
      },
    });
    if ("error" in result) return result;
    return summarizeTagAssignment(result.dry_run, result.results, [...ambiguous]);
  };
}
