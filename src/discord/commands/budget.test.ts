import type { ChatInputCommandInteraction } from "discord.js";
import { describe, expect, it } from "vitest";
import { SELF_BUDGET_GUIDANCE_TEXT } from "../../org-budget/self-view-guidance.js";
import type { DiscordCommandDeps } from "../command-port.js";
import budgetCommand from "./budget.js";

function interactionFor(userId: string) {
  const replies: unknown[] = [];
  const interaction = {
    user: { id: userId },
    reply: async (payload: unknown) => { replies.push(payload); },
  } as unknown as ChatInputCommandInteraction;
  return { interaction, replies };
}

describe("/budget (org-key-budget.md §7.2・D7)", () => {
  it("本人にだけ、 問い合わせ先の決まった文を返す (数値を出さない・メンションしない)", async () => {
    const { interaction, replies } = interactionFor("123456789012345678");
    await budgetCommand.execute(interaction, {} as DiscordCommandDeps);
    expect(replies).toEqual([{ content: SELF_BUDGET_GUIDANCE_TEXT, ephemeral: true, allowedMentions: { parse: [] } }]);
  });

  it("文に数値・金額・割合・依頼者の ID を含めない (J4・CC-OKB-INV-08)", async () => {
    const { interaction, replies } = interactionFor("123456789012345678");
    await budgetCommand.execute(interaction, {} as DiscordCommandDeps);
    const content = (replies[0] as { content: string }).content;
    expect(content).not.toMatch(/[0-9０-９]/);
    expect(content).not.toMatch(/USD|\$|%|％|円/);
    expect(content).toContain("管理者に問い合わせてください");
  });

  it("どの依頼者にも同じ文を返す (人や段の状態で文を変えない)", async () => {
    const first = interactionFor("123456789012345678");
    const second = interactionFor("876543210987654321");
    await budgetCommand.execute(first.interaction, {} as DiscordCommandDeps);
    await budgetCommand.execute(second.interaction, {} as DiscordCommandDeps);
    expect(first.replies).toEqual(second.replies);
  });

});
