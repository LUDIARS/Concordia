/**
 * `/powershell` — 与えられたテキストを Cc のホストの Windows PowerShell で実行する。
 *
 * 権限・検査・監査は実行口 (`PowerShellRunnerPort`) が通す。 ここは Discord の受け答えだけで、
 * 結果はスレッドに返す。
 *
 * @implements CC-PSRUN-01
 * @implements CC-PSRUN-05
 */

import { SlashCommandBuilder } from "discord.js";
import { buildPowerShellReply } from "../../powershell/result-message.js";
import { POWERSHELL_MAX_COMMAND_LENGTH } from "../../powershell/run-command.js";
import type { PowerShellRequest } from "../../powershell/types.js";
import type { DiscordCommandSpec } from "../command-port.js";
import { toDiscordPowerShellReply } from "../powershell-reply.js";

const THREAD_NAME = "PowerShell 実行結果";

const powerShellCommand: DiscordCommandSpec = {
  builder: new SlashCommandBuilder()
    .setName("powershell")
    .setDescription("Cc のホストで Windows PowerShell を実行する (指定された実行者だけ)")
    .addStringOption((option) =>
      option.setName("command")
        .setDescription("実行する PowerShell のテキスト")
        .setRequired(true)
        .setMaxLength(POWERSHELL_MAX_COMMAND_LENGTH)),

  async execute(interaction, deps) {
    const runner = deps.subsidiaryId ? undefined : deps.powerShell;
    if (!runner) {
      await interaction.reply({ content: "PowerShell の実行はこの Bot では使えません。", ephemeral: true });
      return;
    }
    const request: PowerShellRequest = {
      actor: { platform: "discord", userId: interaction.user.id },
      route: "slash",
      subsidiary: false,
      command: interaction.options.getString("command", true),
      origin: { guildId: interaction.guildId, channelId: interaction.channelId, messageId: interaction.id },
    };
    // 権限の無い人への応答は本人にだけ見せる。 拒否も実行口を通して監査に残す。
    const allowed = runner.canRun(request);
    await interaction.deferReply({ ephemeral: !allowed });
    const reply = toDiscordPowerShellReply(buildPowerShellReply(await runner.run(request)));
    if (!allowed || interaction.channel?.isThread()) {
      await interaction.editReply(reply);
      return;
    }
    const header = await interaction.editReply({ content: "PowerShell の結果はこのスレッドに返します。" });
    try {
      const thread = await header.startThread({ name: THREAD_NAME, autoArchiveDuration: 1440 });
      await thread.send(reply);
    } catch (error) {
      // スレッドを作れないチャンネル・権限では、結果を失わないよう応答に直接返す。
      deps.log.warn(`powershell result thread failed channel=${interaction.channelId}: ${(error as Error).message}`);
      await interaction.editReply(reply);
    }
  },
};

export default powerShellCommand;
