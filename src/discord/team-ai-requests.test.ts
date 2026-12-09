import { ChannelType, type Message } from "discord.js";
import { describe, expect, it } from "vitest";
import type { TeamRow, TeamSurfaceBinding } from "../db/teams-repo.js";
import { createTeamAiRequestChannels, teamAiRequestOwner, type TeamAiRequests } from "./team-ai-requests.js";
import { TEAM_AI_REQUEST } from "./team-surface-names.js";

function message(input: { guildId?: string; channelId: string; parentId: string | null; type?: ChannelType }): Message {
  return {
    guildId: input.guildId ?? "guild",
    channelId: input.channelId,
    channel: { type: input.type ?? ChannelType.GuildText, parentId: input.parentId },
  } as unknown as Message;
}

function settings(bindings: TeamSurfaceBinding[]): TeamAiRequests {
  const team = (id: string) => {
    const binding = bindings.find(row => row.team_id === id);
    return binding ? { id, subsidiary_id: binding.subsidiary_id, discord_category_id: binding.discord_category_id } as TeamRow : null;
  };
  return {
    teams: {
      find: async (id) => team(id),
      findBySurfaceChannelId: async (channelId) => {
        const binding = bindings.find(row => row.channel_id === channelId);
        return binding ? team(binding.team_id) : null;
      },
      repos: async () => [],
      surfaceChannelId: async (id, surface) => surface === TEAM_AI_REQUEST
        ? bindings.find(row => row.team_id === id)?.channel_id ?? null
        : null,
      listSurfaceBindings: async () => bindings,
    },
    projects: () => [],
    transaction: write => write({} as never),
  };
}

describe("createTeamAiRequestChannels", () => {
  const bindings: TeamSurfaceBinding[] = [
    { team_id: "head", channel_id: "ask-head", discord_category_id: "cat-head", subsidiary_id: null },
    { team_id: "child", channel_id: "ask-child", discord_category_id: "cat-child", subsidiary_id: "sub-1" },
  ];

  it("handles only head-office request channels inside the team's category, after a refresh", async () => {
    const channels = createTeamAiRequestChannels(settings(bindings));
    expect(channels.handles("guild", message({ channelId: "ask-head", parentId: "cat-head" }))).toBe(false);
    await channels.refresh();
    expect(channels.handles("guild", message({ channelId: "ask-head", parentId: "cat-head" }))).toBe(true);
    expect(channels.handles("guild", message({ channelId: "ask-head", parentId: "elsewhere" }))).toBe(false);
    expect(channels.handles("guild", message({ guildId: "other-guild", channelId: "ask-head", parentId: "cat-head" }))).toBe(false);
    expect(channels.handles("guild", message({ channelId: "ask-child", parentId: "cat-child" }))).toBe(false);
    expect(channels.handles("guild", message({ channelId: "ask-head", parentId: "cat-head", type: ChannelType.PublicThread })))
      .toBe(false);
  });

  it("agrees with the owner read from the database", async () => {
    const requests = settings(bindings);
    expect(await teamAiRequestOwner(requests, "guild", message({ channelId: "ask-head", parentId: "cat-head" }))).toBe("head");
    expect(await teamAiRequestOwner(requests, "guild", message({ channelId: "ask-child", parentId: "cat-child" }))).toBeNull();
  });
});
