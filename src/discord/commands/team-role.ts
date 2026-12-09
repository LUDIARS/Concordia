import { PermissionFlagsBits, SlashCommandBuilder } from "discord.js";
import { canAssignTeamRoleInGuild } from "../../team-role-assignments/policy.js";
import { TeamRoleAssignmentRequest } from "../../team-role-assignments/request.js";
import type { DiscordCommandSpec } from "../command-port.js";

const builder = new SlashCommandBuilder()
  .setName("team-role")
  .setDescription("チームの登録ロールをメンバーに付け外しする")
  .setDMPermission(false)
  .setDefaultMemberPermissions(PermissionFlagsBits.ManageRoles)
  .addStringOption(o => o.setName("team").setDescription("チームの slug または ID").setRequired(true).setMaxLength(120))
  .addStringOption(o => o.setName("role").setDescription("チームに登録したロール名").setRequired(true).setMaxLength(100))
  .addStringOption(o => o.setName("action").setDescription("付与または解除").setRequired(true)
    .addChoices({ name: "付与", value: "add" }, { name: "解除", value: "remove" }))
  .addUserOption(o => o.setName("member").setDescription("メンションから対象メンバーを選択").setRequired(true))
  .addStringOption(o => o.setName("reason").setDescription("操作の理由").setRequired(true).setMaxLength(400))
  .addBooleanOption(o => o.setName("dry_run").setDescription("変更せず結果を確認する"));

const teamRoleCommand: DiscordCommandSpec = {
  builder,
  async execute(interaction, deps) {
    const guildId = interaction.guildId;
    if (!guildId || !canAssignTeamRoleInGuild(deps.guild.id, guildId,
      interaction.memberPermissions?.has(PermissionFlagsBits.ManageRoles) ?? false)) {
      await interaction.reply({ content: "このサーバーの「ロールの管理」権限が必要です。", ephemeral: true });
      return;
    }
    const team = await deps.teams?.findByIdOrSlug(interaction.options.getString("team", true));
    if (!team || team.subsidiary_id !== (deps.subsidiaryId ?? null)) {
      await interaction.reply({ content: "このサーバーのチームが見つかりません。", ephemeral: true });
      return;
    }
    if (!deps.assignTeamRole) {
      await interaction.reply({ content: "ロール操作を利用できません。", ephemeral: true });
      return;
    }
    const request = TeamRoleAssignmentRequest.safeParse({
      role_name: interaction.options.getString("role", true),
      action: interaction.options.getString("action", true),
      discord_user_ids: [interaction.options.getUser("member", true).id],
      reason: interaction.options.getString("reason", true),
      dry_run: interaction.options.getBoolean("dry_run") ?? false,
    });
    if (!request.success) {
      await interaction.reply({ content: "ロール名と理由を確認してください。", ephemeral: true });
      return;
    }
    await interaction.deferReply({ ephemeral: true });
    const result = await deps.assignTeamRole({
      teamId: team.id, actor: { source: "discord", id: interaction.user.id, guildId }, request: request.data,
    });
    const content = "error" in result
      ? `ロールを変更できませんでした。理由 ${result.error}`
      : `${result.dry_run ? "変更予定" : "処理結果"}\n${result.results.map(item =>
        `${item.discord_user_id} ${item.status}${item.status === "failed" ? ` (${item.reason})` : ""}`).join("\n")}`;
    await interaction.editReply({ content, allowedMentions: { parse: [] } });
  },
};

export default teamRoleCommand;
