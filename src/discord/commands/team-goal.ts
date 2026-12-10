import { PermissionFlagsBits, SlashCommandBuilder } from "discord.js";
import { announceTeamGoal } from "../../team-goal-announcements/announce.js";
import type { DiscordCommandSpec } from "../command-port.js";
import { discordGoalTarget } from "../team-goal-target.js";

const builder = new SlashCommandBuilder()
  .setName("team-goal")
  .setDescription("登録したチームロール宛てに目標を告知する")
  .setDMPermission(false)
  .setDefaultMemberPermissions(PermissionFlagsBits.ManageRoles)
  .addStringOption(o => o.setName("team").setDescription("チームの slug または ID").setRequired(true).setMaxLength(120))
  .addRoleOption(o => o.setName("role").setDescription("チームに登録したロール").setRequired(true))
  .addStringOption(o => o.setName("key").setDescription("再確認にも使う依頼キー（半角英数・_・-）")
    .setRequired(true).setMinLength(1).setMaxLength(64))
  .addStringOption(o => o.setName("body").setDescription("目標の本文").setRequired(true).setMaxLength(1900));

const teamGoalCommand: DiscordCommandSpec = {
  builder,
  async execute(interaction, deps) {
    const { guildId, channelId } = interaction;
    if (!guildId || guildId !== deps.guild.id || !interaction.memberPermissions?.has(PermissionFlagsBits.ManageRoles)) {
      await interaction.reply({ content: "このサーバーの「ロールの管理」権限が必要です。", ephemeral: true });
      return;
    }
    const runtime = deps.teamGoalAnnouncements;
    const teams = deps.teams;
    if (!runtime?.isActive() || !teams) {
      await interaction.reply({ content: "目標アナウンスを利用できません。", ephemeral: true });
      return;
    }
    const requestKey = interaction.options.getString("key", true);
    if (!/^[a-zA-Z0-9_-]{1,64}$/.test(requestKey)) {
      await interaction.reply({ content: "依頼キーには半角英数・_・- を使ってください。", ephemeral: true });
      return;
    }
    const subsidiaryId = deps.subsidiaryId ?? null;
    const team = await teams.findByIdOrSlug(interaction.options.getString("team", true));
    if (!team || team.subsidiary_id !== subsidiaryId) {
      await interaction.reply({ content: "このサーバーのチームが見つかりません。", ephemeral: true });
      return;
    }
    await interaction.deferReply({ ephemeral: true });
    let content: string;
    try {
      const target = await discordGoalTarget(deps.guild, teams, {
        guildId, channelId, subsidiaryId, teamId: team.id, actorId: interaction.user.id,
        roleId: interaction.options.getRole("role", true).id,
      });
      if ("error" in target) {
        content = target.error;
      } else {
        const result = await announceTeamGoal({ guildId, teamId: team.id, requestKey }, target,
          interaction.options.getString("body", true), runtime.store, runtime.isActive);
        if ("messageId" in result) {
          const label = result.status === "sent" ? "目標を投稿しました。" : "この依頼は投稿済みです。";
          content = `${label}\nhttps://discord.com/channels/${guildId}/${channelId}/${result.messageId}`;
        } else {
          content = {
            invalid_body: "空欄やメンションを含む本文は投稿できません。本文を確認してください。",
            unavailable: "目標アナウンスを利用できません。",
            conflict: "この依頼キーは異なる内容または宛先で使われています。",
            unknown: "投稿結果を確定できません。同じ告知を別キーで実行する前に、目標チャンネルのBot投稿を確認してください。",
          }[result.status];
          if (result.status === "unknown") deps.log.warn(`team-goal receipt unknown team=${team.id} key=${requestKey}`);
        }
      }
    } catch {
      deps.log.warn(`team-goal lookup or reservation failed team=${team.id} key=${requestKey}`);
      content = "目標アナウンスの設定・権限または配信台帳を確認できませんでした。";
    }
    await interaction.editReply({ content, allowedMentions: { parse: [] } });
  },
};

export default teamGoalCommand;
