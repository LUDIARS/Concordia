import { DiscordAPIError, PermissionFlagsBits, RESTJSONErrorCodes, type Guild, type Role } from "discord.js";
import type { TeamsRepo } from "../db/teams-repo.js";
import type { AssignmentFailure, TeamRoleGuild } from "../team-role-assignments/assign.js";
import { selectAssignableRole, type AssignmentRole } from "../team-role-assignments/policy.js";
import { postTeamAuditCard, type TeamAuditCardDeps } from "./team-audit-card.js";

export type TeamRoleGuildDirectory = Map<string | null, () => Guild | null>;

function roleSnapshot(role: Role): AssignmentRole {
  return { id: role.id, name: role.name, managed: role.managed, permissions: role.permissions.bitfield,
    mentionable: role.mentionable, hoist: role.hoist };
}

function discordFailure(error: unknown): AssignmentFailure | "not_member" {
  if (error instanceof DiscordAPIError) {
    if (error.code === RESTJSONErrorCodes.UnknownMember) return "not_member";
    if (error.status === 403) return "discord_denied";
  }
  return "discord_unavailable";
}

export function teamRoleGuild(
  lookup: () => Guild | null,
  teamsRepo: TeamsRepo,
  log: TeamAuditCardDeps["log"],
): TeamRoleGuild | null {
  const guild = lookup();
  if (!guild) return null;
  const active = () => lookup() === guild;
  return {
    id: guild.id,
    async listRoles() {
      if (!active()) return { error: "discord_unavailable" };
      try {
        const roles = await guild.roles.fetch();
        return { roles: roles.map(roleSnapshot) };
      } catch (error) {
        return { error: discordFailure(error) === "discord_denied" ? "discord_denied" : "discord_unavailable" };
      }
    },
    async actorCanManage(actorId, roleId) {
      if (!active()) return false;
      const role = guild.roles.cache.get(roleId);
      if (!role) return false;
      try {
        const actor = await guild.members.fetch({ user: actorId, force: true });
        return actor.permissions.has(PermissionFlagsBits.ManageRoles) &&
          (actor.id === guild.ownerId || actor.roles.highest.comparePositionTo(role) > 0);
      } catch {
        // Discord must confirm the actor's current guild permissions before any mutation.
        return false;
      }
    },
    async readMember(userId, roleId) {
      if (!active()) return { error: "discord_unavailable" };
      try {
        const member = await guild.members.fetch({ user: userId, force: true });
        return { hasRole: member.roles.cache.has(roleId) };
      } catch (error) {
        return { error: discordFailure(error) };
      }
    },
    async changeMember(userId, roleId, roleName, action, auditId) {
      if (!active()) return "discord_unavailable";
      const selected = selectAssignableRole(roleName, [roleName], guild.roles.cache.map(roleSnapshot));
      if ("error" in selected || selected.roleId !== roleId) return "role_changed";
      const role = guild.roles.cache.get(roleId);
      if (!role?.editable) return "bot_cannot_manage_role";
      const options = { user: userId, role: roleId, reason: `Cc team role assignment ${auditId}` };
      try {
        if (action === "add") await guild.members.addRole(options);
        else await guild.members.removeRole(options);
        return null;
      } catch (error) {
        return discordFailure(error);
      }
    },
    async publish(auditId, audit, results) {
      if (!active()) {
        log.warn(`team role assignment notification unavailable audit=${auditId}`);
        return;
      }
      try {
        await postTeamAuditCard({ guild, teamsRepo, log }, {
          kind: "role-assignment", eventId: auditId, teamId: audit.teamId,
          roleId: audit.roleId ?? "", action: audit.action, statuses: results.map(result => result.status),
        });
      } catch {
        // The Discord assignment and its audit are already committed before the delivery attempt.
        log.warn(`team role assignment notification failed audit=${auditId}`);
      }
    },
  };
}
