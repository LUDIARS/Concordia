// @implements SPEC-PBUDGET-VIEW
import { SlashCommandBuilder } from "discord.js";
import type { DiscordCommandSpec } from "../command-port.js";

/**
 * /budget — 自分の個人の AI 予算の確認先を案内する (spec/feature/personal-ai-budget.md §7)。
 *
 * 2026-12-06 (neco 決定): 残量・費用は Discord/Slack に投稿しない。 予算の数値は出さず、
 * Concordia の WebUI (個人予算) へ案内する文面を本人にだけ返す。
 */
const budgetCommand: DiscordCommandSpec = {
  builder: new SlashCommandBuilder()
    .setName("budget")
    .setDescription("自分の AI 予算の確認先 (Concordia の WebUI) を案内する (本人にだけ表示)"),
  async execute(interaction, deps) {
    const budget = deps.personalBudget;
    if (!budget) {
      await interaction.reply({ content: "個人の AI 予算はこの Bot で使えません。", ephemeral: true });
      return;
    }
    await interaction.reply({
      content: budget.renderBudget(interaction.user.id).slice(0, 1900),
      ephemeral: true,
      allowedMentions: { parse: [] },
    });
  },
};

export default budgetCommand;
