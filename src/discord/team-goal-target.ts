import { ChannelType, PermissionFlagsBits, type Guild } from "discord.js";
import { parseTeamSettings } from "../api/teams.js";
import type { TeamsRepo } from "../db/teams-repo.js";
import { TEAM_CARD_SURFACE } from "../shared/team-card-routing.js";
import type { AssignmentRole } from "../team-role-assignments/policy.js";
import { resolveGoalTarget, type GoalMessage, type GoalRequestTarget } from "../team-goal-announcements/policy.js";

type GoalTeams = Pick<TeamsRepo, "find" | "listForSubsidiary" | "surfaceChannelId" | "hasExclusiveSurfaceChannel">;
type GoalDestination = { channelId: string; roleId: string; send(message: GoalMessage): Promise<string> };

export async function discordGoalTarget(guild: Guild, teams: GoalTeams, request: GoalRequestTarget & {
  actorId: string;
  teamId: string;
}): Promise<GoalDestination | { error: string }> {
  const surface = TEAM_CARD_SURFACE["director-plan"];
  const initial = await teams.find(request.teamId);
  if (!initial || initial.subsidiary_id !== request.subsidiaryId || guild.id !== request.guildId
    || await teams.surfaceChannelId(request.teamId, surface) !== request.channelId) {
    return { error: "指定チームの「目標」チャンネルで実行してください。" };
  }

  const [channel, roles, actor, bot] = await Promise.all([
    guild.channels.fetch(request.channelId, { force: true }),
    guild.roles.fetch(),
    guild.members.fetch({ user: request.actorId, force: true }),
    guild.members.fetchMe({ force: true }),
  ]);
  if (channel?.type !== ChannelType.GuildText) return { error: "登録された目標チャンネルを確認できませんでした。" };
  if (!actor.permissions.has(PermissionFlagsBits.ManageRoles)
    || !channel.permissionsFor(actor)?.has([PermissionFlagsBits.ViewChannel, PermissionFlagsBits.SendMessages])) {
    return { error: "ロール管理権限と目標チャンネルへの投稿権限が必要です。" };
  }

  // Read the registration again after the Discord lookups.
  const team = await teams.find(request.teamId);
  if (!team || team.subsidiary_id !== request.subsidiaryId) return { error: "チームの所属を確認できませんでした。" };
  const otherRoleNames = (await teams.listForSubsidiary(request.subsidiaryId))
    .filter(other => other.id !== team.id)
    .flatMap(other => parseTeamSettings(other).discord_role_names ?? []);
  const roleSnapshots: AssignmentRole[] = roles.map(role => ({
    id: role.id, name: role.name, managed: role.managed, permissions: role.permissions.bitfield,
    mentionable: role.mentionable, hoist: role.hoist,
  }));
  const target = resolveGoalTarget({
    subsidiaryId: team.subsidiary_id,
    categoryId: team.discord_category_id,
    goalChannelId: await teams.surfaceChannelId(team.id, surface),
    exclusive: await teams.hasExclusiveSurfaceChannel(team.id, surface, request.channelId),
    roleNames: parseTeamSettings(team).discord_role_names ?? [],
    otherRoleNames,
  }, request, { id: channel.id, guildId: channel.guildId, categoryId: channel.parentId }, roleSnapshots);
  if ("error" in target) return { error: "目標チャンネルとチームロールの登録を照合できませんでした。" };
  const role = roles.get(target.roleId);
  if (!role || (actor.id !== guild.ownerId && actor.roles.highest.comparePositionTo(role) <= 0)) {
    return { error: "指定ロールを管理できる運用担当者が実行してください。" };
  }
  // Registered team roles are non-mentionable. Send only if the Bot can notify them as configured.
  if (!channel.permissionsFor(bot)?.has([
    PermissionFlagsBits.ViewChannel, PermissionFlagsBits.SendMessages, PermissionFlagsBits.MentionEveryone,
  ])) {
    return { error: "現在のBot権限では指定ロールに通知できません。" };
  }
  return {
    channelId: channel.id,
    roleId: role.id,
    async send(options) {
      const posted = await channel.send(options);
      if (posted.author.id !== bot.id || posted.channelId !== channel.id || posted.content !== options.content
        || posted.mentions.everyone || posted.mentions.users.size || posted.mentions.roles.size !== 1
        || !posted.mentions.roles.has(role.id)) {
        throw new Error("Discord team goal receipt does not match the requested message");
      }
      return posted.id;
    },
  };
}
