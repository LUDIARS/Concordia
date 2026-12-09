import { describe, expect, it } from "vitest";
import { resolveTeamFromChannel, type TeamChannelLookup } from "./team-channel-binding.js";

function lookup(rows: {
  surfaces?: Record<string, { id: string; name: string }>;
  categories?: Record<string, { id: string; name: string }>;
}): TeamChannelLookup {
  return {
    findBySurfaceChannelId: async (id) => rows.surfaces?.[id] ?? null,
    findByDiscordCategoryId: async (id) => rows.categories?.[id] ?? null,
  };
}

describe("resolveTeamFromChannel", () => {
  it("binds a team when the command runs on one of its surfaces", async () => {
    const source = lookup({ surfaces: { "surface-1": { id: "team_a", name: "SampleLab" } } });
    expect(await resolveTeamFromChannel(source, { channelId: "surface-1", parentId: null, categoryId: null }))
      .toEqual({ teamId: "team_a", teamName: "SampleLab", via: "surface" });
  });

  it("binds through the parent when spawned inside a forum thread", async () => {
    const source = lookup({ surfaces: { forum: { id: "team_a", name: "SampleLab" } } });
    expect(await resolveTeamFromChannel(source, { channelId: "thread-9", parentId: "forum", categoryId: "cat" }))
      .toEqual({ teamId: "team_a", teamName: "SampleLab", via: "thread-parent-surface" });
  });

  it("falls back to the owning category", async () => {
    const source = lookup({ categories: { cat: { id: "team_a", name: "SampleLab" } } });
    expect(await resolveTeamFromChannel(source, { channelId: "random", parentId: null, categoryId: "cat" }))
      .toEqual({ teamId: "team_a", teamName: "SampleLab", via: "category" });
  });

  it("prefers the nearest surface over the category", async () => {
    const source = lookup({
      surfaces: { "surface-1": { id: "team_near", name: "Near" } },
      categories: { cat: { id: "team_far", name: "Far" } },
    });
    expect((await resolveTeamFromChannel(source, { channelId: "surface-1", parentId: null, categoryId: "cat" }))?.teamId)
      .toBe("team_near");
  });

  it("returns null outside every team surface so the session stays unassigned", async () => {
    const source = lookup({});
    expect(await resolveTeamFromChannel(source, { channelId: "c", parentId: "p", categoryId: "cat" })).toBeNull();
    expect(await resolveTeamFromChannel(source, { channelId: null, parentId: null, categoryId: null })).toBeNull();
  });
});
