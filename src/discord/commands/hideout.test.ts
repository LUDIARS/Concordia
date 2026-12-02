import { MessageFlags, type ChatInputCommandInteraction, type Guild } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import type { HideoutChannelPort, HideoutService } from "../../consultation/hideout/service.js";
import type { DiscordCommandDeps } from "../command-port.js";
import { commandNamesForRegistration } from "../commands.js";
import hideoutCommand from "./hideout.js";

describe("/hideout registration", () => {
  it("registers a guild command in HQ and subsidiaries with an argument-free start", () => {
    expect(commandNamesForRegistration()).toContain("hideout");
    expect(commandNamesForRegistration({ subsidiary: true })).toContain("hideout");
    const { name, name_localizations, options } = hideoutCommand.builder.toJSON();
    expect(name).toBe("hideout");
    expect(name_localizations).toBeUndefined();
    expect(options?.map(option => option.name)).toEqual(["start", "invite", "remove", "close"]);
    expect(options?.[0]).toMatchObject({ options: [] });
  });
});

it("defers privately and reports provisioning failures without sending Discord exception details", async () => {
  const start = vi.fn().mockRejectedValue(new Error("raw Discord exception"));
  const guild = { id: "guild" } as Guild;
  const interaction = {
    guild, id: "request", user: { id: "owner" }, options: { getSubcommand: () => "start" },
    deferReply: vi.fn(), editReply: vi.fn(),
  };
  await hideoutCommand.execute(interaction as unknown as ChatInputCommandInteraction, {
    log: { warn: vi.fn(), info: vi.fn() },
    hideout: { service: { start } as unknown as HideoutService, channelPort: () => ({}) as HideoutChannelPort },
  } as unknown as DiscordCommandDeps);
  expect(interaction.deferReply).toHaveBeenCalledWith({ flags: MessageFlags.Ephemeral });
  expect(interaction.editReply).toHaveBeenCalledWith({
    content: "個人相談の部屋の作成を確認できませんでした。Bot の権限を運用担当に確認してください。",
    allowedMentions: { parse: [] },
  });
});
