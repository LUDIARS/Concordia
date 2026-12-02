// @implements SPEC-HIDEOUT
import { MessageFlags, SlashCommandBuilder } from "discord.js";
import type { HideoutOperation } from "../../consultation/hideout/policy.js";
import type { HideoutOperationError } from "../../consultation/hideout/service.js";
import type { DiscordCommandSpec } from "../command-port.js";

const ERRORS: Record<HideoutOperationError, string> = {
  not_found: "このチャンネルは個人相談の部屋ではありません。",
  not_ready: "この相談の準備がまだ終わっていません。",
  closed: "この相談は終了しています。",
  not_allowed: "この操作は相談者本人と権限者だけが行えます。",
  cannot_remove_requester: "相談者本人は閲覧者から外せません。",
  busy: "別の操作を処理中です。時間をおいてお試しください。",
  channel_missing: "個人相談のチャンネルが見つかりません。",
  member_missing: "そのユーザーはこのサーバーに在籍していません。",
};

const CONFIRMATIONS = {
  invite: "閲覧者に加えました。",
  remove: "閲覧者から外しました。",
  close: "相談を終了しました。この部屋は閲覧専用で残ります。",
};

const hideoutCommand = {
  builder: new SlashCommandBuilder()
    .setName("hideout")
    .setDescription("講師・スタッフと個人相談する")
    .addSubcommand(sub => sub.setName("start").setDescription("非公開の個人相談部屋を作る"))
    .addSubcommand(sub => sub.setName("invite").setDescription("個人相談の閲覧者に加える")
      .addUserOption(option => option.setName("user").setDescription("招待する人").setRequired(true)))
    .addSubcommand(sub => sub.setName("remove").setDescription("個人相談の閲覧者から外す")
      .addUserOption(option => option.setName("user").setDescription("外す人").setRequired(true)))
    .addSubcommand(sub => sub.setName("close").setDescription("個人相談を終了し、閲覧専用にする")),
  async execute(interaction, deps) {
    const guild = interaction.guild;
    if (!guild || !deps.hideout) {
      await interaction.reply({ content: "このサーバーでは個人相談を利用できません。", flags: MessageFlags.Ephemeral });
      return;
    }
    const sub = interaction.options.getSubcommand();
    if (sub !== "start" && sub !== "invite" && sub !== "remove" && sub !== "close") {
      await interaction.reply({ content: "指定された個人相談の操作は使えません。", flags: MessageFlags.Ephemeral });
      return;
    }
    const { service, channelPort } = deps.hideout;
    await interaction.deferReply({ flags: MessageFlags.Ephemeral });
    let content: string;
    try {
      const port = channelPort(guild);
      if (sub === "start") {
        const id = await service.start(port, { id: interaction.id, guildId: guild.id, requesterId: interaction.user.id });
        content = id ? `<#${id}> に個人相談の部屋を作りました。` : "個人相談の部屋を確認できませんでした。運用担当に確認してください。";
      } else {
        let operation: HideoutOperation = { action: "close" };
        if (sub === "invite" || sub === "remove") {
          const target = interaction.options.getUser("user", true);
          if (target.bot) {
            await interaction.editReply("Bot の閲覧権限は変更できません。");
            return;
          }
          operation = { action: sub, userId: target.id };
        }
        const denied = await service.operate(port, {
          guildId: guild.id, channelId: interaction.channelId, actorId: interaction.user.id, operation,
        });
        content = denied ? ERRORS[denied] : CONFIRMATIONS[operation.action];
      }
    } catch {
      deps.log.warn(`hideout ${sub} failed guild=${guild.id} interaction=${interaction.id}`);
      content = sub === "start"
        ? "個人相談の部屋の作成を確認できませんでした。Bot の権限を運用担当に確認してください。"
        : "権限の変更を確認できませんでした。Bot の権限を確認してからお試しください。";
    }
    await interaction.editReply({ content, allowedMentions: { parse: [] } });
  },
} satisfies DiscordCommandSpec;

export default hideoutCommand;
