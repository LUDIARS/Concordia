import Database from "better-sqlite3";
import {
  ChannelType, Collection, PermissionFlagsBits, PermissionsBitField,
  type ChatInputCommandInteraction,
} from "discord.js";
import { afterEach, describe, expect, it, vi } from "vitest";
import { teamGoalAnnouncementMigration } from "../../db/team-goal-announcement-migration.js";
import { createGoalDeliveryStore } from "../../db/team-goal-announcement-repo.js";
import { testDbPort } from "../../../tests/helpers/db.js";
import type { GoalMessage } from "../../team-goal-announcements/policy.js";
import type { DiscordCommandDeps } from "../command-port.js";
import { dispatchInteraction } from "../commands.js";

const dbs: Database.Database[] = [];
afterEach(() => { for (const db of dbs.splice(0)) db.close(); });

function fixture() {
  const db = new Database(":memory:");
  dbs.push(db);
  teamGoalAnnouncementMigration.up(db);
  const store = createGoalDeliveryStore(testDbPort(db));
  const role = { id: "12", name: "Clicker A", managed: false, permissions: new PermissionsBitField(), mentionable: false, hoist: false };
  const team = { id: "team", subsidiary_id: "company", discord_category_id: "category",
    settings_json: JSON.stringify({ discord_role_names: [role.name] }) };
  const actor = { id: "operator", permissions: new PermissionsBitField(PermissionFlagsBits.ManageRoles),
    roles: { highest: { comparePositionTo: vi.fn(() => 1) } } };
  const bot = { id: "bot" };
  const send = vi.fn(async (message: GoalMessage) => ({
    id: "24", author: bot, channelId: "goal", content: message.content,
    mentions: { everyone: false, users: new Collection(), roles: new Collection([[role.id, role]]) },
  }));
  const channel = {
    id: "goal", guildId: "guild", parentId: "category", type: ChannelType.GuildText,
    permissionsFor: vi.fn(() => new PermissionsBitField([
      PermissionFlagsBits.ViewChannel, PermissionFlagsBits.SendMessages, PermissionFlagsBits.MentionEveryone,
    ])),
    send,
  };
  const guild = {
    id: "guild", ownerId: "owner",
    channels: { fetch: vi.fn(async () => channel) },
    roles: { fetch: vi.fn(async () => new Collection([[role.id, role]])) },
    members: { fetch: vi.fn(async () => actor), fetchMe: vi.fn(async () => bot) },
  };
  const teams = {
    find: () => team, findByIdOrSlug: () => team, listForSubsidiary: vi.fn(() => [team]),
    surfaceChannelId: vi.fn(() => "goal"), hasExclusiveSurfaceChannel: vi.fn(() => true),
  };
  const isActive = vi.fn(() => true);
  const deps = { guild, teams, subsidiaryId: "company", teamGoalAnnouncements: { store, isActive },
    log: { info: vi.fn(), warn: vi.fn() } };
  function interaction(body = "企画を一つに絞りましょう。") {
    const options = { team: "clicker-a", key: "goal-dec-03", body };
    return {
      type: 2, commandName: "team-goal", guildId: "guild", channelId: "goal",
      user: actor, memberPermissions: actor.permissions,
      options: { getString: (name: keyof typeof options) => options[name], getRole: () => role },
      isChatInputCommand: () => true, isAutocomplete: () => false, isButton: () => false,
      isModalSubmit: () => false, isMessageContextMenuCommand: () => false,
      reply: vi.fn(async () => undefined), deferReply: vi.fn(async () => undefined),
      editReply: vi.fn(async () => undefined),
    };
  }
  const dispatch = (input = interaction()) =>
    dispatchInteraction(input as unknown as ChatInputCommandInteraction, deps as unknown as DiscordCommandDeps);
  return { db, deps, dispatch, interaction, guild, actor, send, teams, channel, isActive, role };
}

describe("/team-goal dispatch", () => {
  it("sends one role mention and returns the original URL after reopening the receipt store", async () => {
    const f = fixture();
    const first = f.interaction();
    await f.dispatch(first);
    expect(f.send).toHaveBeenCalledExactlyOnceWith({
      content: "<@&12>\n企画を一つに絞りましょう。",
      allowedMentions: { parse: [], roles: ["12"], users: [], repliedUser: false },
      nonce: expect.any(String), enforceNonce: true,
    });
    expect(first.editReply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("/guild/goal/24") }));
    f.deps.teamGoalAnnouncements.store = createGoalDeliveryStore(testDbPort(f.db));
    const repeat = f.interaction();
    await f.dispatch(repeat);
    expect(repeat.editReply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("投稿済み") }));
    await f.dispatch(f.interaction("異なる目標"));
    expect(f.send).toHaveBeenCalledOnce();
  });

  it("retains an ambiguous reservation and does not resend after transport failure", async () => {
    const f = fixture();
    f.send.mockRejectedValueOnce(new Error("response lost"));
    await f.dispatch();
    f.deps.teamGoalAnnouncements.store = createGoalDeliveryStore(testDbPort(f.db));
    const repeat = f.interaction();
    await f.dispatch(repeat);
    expect(repeat.editReply).toHaveBeenCalledWith(expect.objectContaining({ content: expect.stringContaining("確定できません") }));
    expect(f.send).toHaveBeenCalledOnce();
  });

  it("permits only one delivery when the same key is dispatched concurrently", async () => {
    const f = fixture();
    await Promise.all([f.dispatch(), f.dispatch()]);
    expect(f.send).toHaveBeenCalledOnce();
  });

  it("rejects a stale permission, wrong channel, shared role, and shutdown", async () => {
    const f = fixture();
    const wrongChannel = { ...f.interaction(), channelId: "other" };
    await f.dispatch(wrongChannel);
    f.guild.members.fetch.mockResolvedValueOnce({ ...f.actor, permissions: new PermissionsBitField() });
    await f.dispatch();
    const team = f.teams.find();
    f.teams.listForSubsidiary.mockReturnValueOnce([team, { ...team, id: "another-team" }]);
    await f.dispatch();
    f.isActive.mockReturnValueOnce(true).mockReturnValueOnce(false);
    await f.dispatch();
    expect(f.send).not.toHaveBeenCalled();
  });

  it("ignores injected mentions and rejects when the Bot lacks its existing permission", async () => {
    const f = fixture();
    await f.dispatch(f.interaction("<@&other> @everyone"));
    f.channel.permissionsFor.mockReturnValue(new PermissionsBitField([
      PermissionFlagsBits.ViewChannel, PermissionFlagsBits.SendMessages,
    ]));
    await f.dispatch();
    expect(f.send).not.toHaveBeenCalled();
  });
});
