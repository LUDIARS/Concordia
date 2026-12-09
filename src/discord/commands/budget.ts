// @implements spec/feature/org-key-budget.md (SPEC-CC-ORG-KEY-BUDGET) §7.2・§12 (D7)
import { SlashCommandBuilder } from "discord.js";
import { SELF_BUDGET_GUIDANCE_TEXT } from "../../org-budget/self-view-guidance.js";
import type { DiscordCommandSpec } from "../command-port.js";

/**
 * /budget — AI の相談の上限と使用の問い合わせ先を案内する (本人にだけ表示)。
 *
 * 予算は組織キー予算 (spec/feature/org-key-budget.md) で数える。 本人が自分で見る口は F2・F7 と一緒に作り、
 * それまでは持ち主が WebUI で見て伝える (持ち主の判断 D7)。 ここでは問い合わせ先だけを返し、 数値は Discord に出さない (J4)。
 * 依頼者の ID は読まず、 どこにも記録しない。
 */
const budgetCommand: DiscordCommandSpec = {
  builder: new SlashCommandBuilder()
    .setName("budget")
    .setDescription("AI の相談の上限と使用の問い合わせ先を案内する (本人にだけ表示)"),
  async execute(interaction) {
    await interaction.reply({ content: SELF_BUDGET_GUIDANCE_TEXT, ephemeral: true, allowedMentions: { parse: [] } });
  },
};

export default budgetCommand;
