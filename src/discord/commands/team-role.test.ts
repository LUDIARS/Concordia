import { PermissionFlagsBits, PermissionsBitField, type ChatInputCommandInteraction } from "discord.js";
import { describe, expect, it, vi } from "vitest";
import type { AssignTeamRole } from "../../team-role-assignments/assign.js";
import type { DiscordCommandDeps } from "../command-port.js";
import teamRole from "./team-role.js";

const memberId = "123456789012345678";

function fixture(permission = 0n, guildId = "own-guild", owner = "company") {
  const assignTeamRole = vi.fn<AssignTeamRole>(async () => ({ role_id: "role", dry_run: false, results: [] }));
  const options = { team: "clickers", role: "Clicker", action: "add", reason: "運用確認" };
  const raw = {
    guildId, memberPermissions: new PermissionsBitField(permission), user: { id: "operator" },
    options: { getString: (name: keyof typeof options) => options[name], getUser: () => ({ id: memberId, username: "private" }), getBoolean: () => null },
    reply: vi.fn(), deferReply: vi.fn(), editReply: vi.fn(),
  };
  const deps = {
    guild: { id: "own-guild" }, teams: { findByIdOrSlug: () => ({ id: "team", subsidiary_id: owner }) },
    subsidiaryId: "company", assignTeamRole,
  } as unknown as DiscordCommandDeps;
  return { execute: () => teamRole.execute(raw as unknown as ChatInputCommandInteraction, deps), raw, assignTeamRole };
}

describe("/team-role", () => {
  it.each([
    [0n, "own-guild", "company"],
    [PermissionFlagsBits.ManageRoles, "other-guild", "company"],
    [PermissionFlagsBits.ManageRoles, "own-guild", "other-company"],
  ])("denies an unprivileged or out-of-scope actor", async (permission, guild, owner) => {
    const { execute, raw, assignTeamRole } = fixture(permission, guild, owner);
    await execute();
    expect(raw.reply).toHaveBeenCalledWith(expect.objectContaining({ ephemeral: true }));
    expect(assignTeamRole).not.toHaveBeenCalled();
  });

  it("hands off only the user ID selected with the Discord user option", async () => {
    const { execute, assignTeamRole } = fixture(PermissionFlagsBits.ManageRoles);
    await execute();
    expect(assignTeamRole).toHaveBeenCalledExactlyOnceWith({
      teamId: "team", actor: { source: "discord", id: "operator", guildId: "own-guild" },
      request: { role_name: "Clicker", action: "add", discord_user_ids: [memberId], reason: "運用確認", dry_run: false },
    });
  });
});
