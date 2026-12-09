import { decideMemberChange, selectAssignableRole } from "./policy.js";
import type { AssignmentRole, MemberChangeStatus, RoleAssignmentAction, RoleSelectionError } from "./policy.js";
import type { MemberTags } from "./member-tags.js";
import type { Awaitable } from "../shared/awaitable.js";

export interface RoleAssignmentRequest {
  role_name: string;
  action: RoleAssignmentAction;
  discord_user_ids: readonly string[];
  dry_run?: boolean;
}

export type AssignmentFailure = "discord_unavailable" | "discord_denied" | "bot_cannot_manage_role" | "role_changed";
export type AssignmentError = RoleSelectionError | AssignmentFailure | "actor_cannot_manage_role" | "team_not_found";
export type MemberResult = { discord_user_id: string } & (
  { status: MemberChangeStatus | "not_member" } | { status: "failed"; reason: AssignmentFailure }
);
export type AssignmentOutcome = { error: AssignmentError } |
  { role_id: string; dry_run: boolean; results: MemberResult[] };

export interface AssignmentAudit {
  teamId: string;
  guildId: string;
  actor: string;
  roleId: string | null;
  action: RoleAssignmentAction;
  dryRun: boolean;
  error: AssignmentError | null;
  userIds: readonly string[];
}

type RoleList = { roles: readonly AssignmentRole[] } | { error: AssignmentFailure };
export interface TeamRoleGuild {
  id: string;
  listRoles(): Promise<RoleList>;
  actorCanManage(actorId: string, roleId: string): Promise<boolean>;
  readMember(userId: string, roleId: string): Promise<{ hasRole: boolean } | { error: AssignmentFailure | "not_member" }>;
  changeMember(userId: string, roleId: string, roleName: string, action: RoleAssignmentAction, auditId: string): Promise<AssignmentFailure | "not_member" | null>;
  publish(auditId: string, audit: AssignmentAudit, results: readonly MemberResult[]): Promise<void>;
}

export interface TeamRoleAssignmentInput {
  teamId: string;
  actor: { source: "discord"; id: string; guildId: string } | { source: "http"; id: string };
  request: RoleAssignmentRequest;
  selectionGuard?: { guildId: string; isCurrent(team: TeamRoleSettings): boolean };
}
export type AssignTeamRole = (input: TeamRoleAssignmentInput) => Promise<AssignmentOutcome>;

export interface TeamRoleSettings {
  subsidiaryId: string | null;
  roleNames: readonly string[];
  memberTags?: MemberTags;
}

interface AssignmentPorts {
  findTeam(teamId: string): Awaitable<TeamRoleSettings | null>;
  guildFor(subsidiaryId: string | null): TeamRoleGuild | null;
  startAudit(audit: AssignmentAudit): Promise<string>;
  recordResult(auditId: string, result: MemberResult): Promise<void>;
}

export function createAssignTeamRole(ports: AssignmentPorts): AssignTeamRole {
  const pendingByGuild = new Map<string, Promise<void>>();
  return async ({ teamId, actor, request, selectionGuard }) => {
    const team = await ports.findTeam(teamId);
    if (!team) return { error: "team_not_found" };
    const guild = ports.guildFor(team.subsidiaryId);
    if (!guild) return { error: "discord_unavailable" };
    if (actor.source === "discord" && actor.guildId !== guild.id) return { error: "team_not_found" };
    if (selectionGuard && guild.id !== selectionGuard.guildId) return { error: "role_changed" };

    const previous = pendingByGuild.get(guild.id) ?? Promise.resolve();
    const work = previous.then(async (): Promise<AssignmentOutcome> => {
      const current = await ports.findTeam(teamId);
      if (!current || current.subsidiaryId !== team.subsidiaryId) return { error: "team_not_found" };
      if (selectionGuard && !selectionGuard.isCurrent(current)) return { error: "role_changed" };
      const audit: AssignmentAudit = {
        teamId, guildId: guild.id, actor: `${actor.source}:${actor.id}`, roleId: null,
        action: request.action, dryRun: request.dry_run ?? false, userIds: [...new Set(request.discord_user_ids)], error: null,
      };
      const reject = async (error: AssignmentError): Promise<AssignmentOutcome> => {
        await ports.startAudit({ ...audit, error });
        return { error };
      };
      if (!current.roleNames.includes(request.role_name)) return reject("role_not_configured");
      const list = await guild.listRoles();
      if ("error" in list) return reject(list.error);
      const selection = selectAssignableRole(request.role_name, current.roleNames, list.roles);
      if ("error" in selection) return reject(selection.error);
      audit.roleId = selection.roleId;
      if (actor.source === "discord" && !await guild.actorCanManage(actor.id, selection.roleId)) {
        return reject("actor_cannot_manage_role");
      }

      const auditId = await ports.startAudit(audit);
      const results: MemberResult[] = [];
      for (const userId of audit.userIds) {
        const result = await assignMember(guild, userId, selection.roleId, request.role_name, audit, auditId, async () => {
          const latest = await ports.findTeam(teamId);
          return latest !== null && latest.subsidiaryId === team.subsidiaryId &&
            latest.roleNames.includes(request.role_name) && (!selectionGuard || selectionGuard.isCurrent(latest));
        });
        await ports.recordResult(auditId, result);
        results.push(result);
      }
      if (!audit.dryRun && results.length > 0) await guild.publish(auditId, audit, results);
      return { role_id: selection.roleId, dry_run: audit.dryRun, results };
    });
    const tail = work.then(() => undefined, () => undefined);
    pendingByGuild.set(guild.id, tail);
    try {
      return await work;
    } finally {
      if (pendingByGuild.get(guild.id) === tail) pendingByGuild.delete(guild.id);
    }
  };
}

async function assignMember(
  guild: TeamRoleGuild, userId: string, roleId: string, roleName: string,
  audit: AssignmentAudit, auditId: string, stillConfigured: () => Promise<boolean>,
): Promise<MemberResult> {
  const discord_user_id = userId;
  const member = await guild.readMember(userId, roleId);
  if ("error" in member) return memberFailure(discord_user_id, member.error);
  const decision = decideMemberChange(audit.action, member.hasRole, audit.dryRun);
  if (decision.mutate) {
    if (!(await stillConfigured())) return memberFailure(discord_user_id, "role_changed");
    const error = await guild.changeMember(userId, roleId, roleName, audit.action, auditId);
    if (error) return memberFailure(discord_user_id, error);
  }
  return { discord_user_id, status: decision.status };
}

function memberFailure(discord_user_id: string, reason: AssignmentFailure | "not_member"): MemberResult {
  return reason === "not_member" ? { discord_user_id, status: reason } : { discord_user_id, status: "failed", reason };
}
