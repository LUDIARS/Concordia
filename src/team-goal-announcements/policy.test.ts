import { describe, expect, it } from "vitest";
import { goalMessage, resolveGoalTarget, type GoalTeam } from "./policy.js";

const role = { id: "role", name: "Clicker", managed: false, permissions: 0n, mentionable: false, hoist: false };
const request = { subsidiaryId: "company", guildId: "guild", channelId: "goal", roleId: role.id };
const channel = { id: "goal", guildId: "guild", categoryId: "team-category" };
const team: GoalTeam = {
  subsidiaryId: "company", categoryId: "team-category", goalChannelId: "goal", exclusive: true,
  roleNames: ["Clicker"], otherRoleNames: [],
};

describe("team goal policy", () => {
  it("returns the one registered role from the owning guild and goal channel", () => {
    expect(resolveGoalTarget(team, request, channel, [role])).toEqual({ roleId: role.id });
  });

  it.each<Partial<GoalTeam>>([
    { subsidiaryId: "another-company" }, { categoryId: null }, { goalChannelId: "other-goal" },
    { exclusive: false }, { otherRoleNames: [role.name] }, { roleNames: ["Other"] },
  ])("rejects inconsistent registration %o", patch => {
    expect(resolveGoalTarget({ ...team, ...patch }, request, channel, [role])).toHaveProperty("error");
  });

  it("rejects wrong guild or category, unknown role, duplicate name, and @everyone", () => {
    expect(resolveGoalTarget(team, request, { ...channel, guildId: "other" }, [role])).toHaveProperty("error");
    expect(resolveGoalTarget(team, request, { ...channel, categoryId: "other" }, [role])).toHaveProperty("error");
    expect(resolveGoalTarget(team, request, channel, [])).toHaveProperty("error");
    expect(resolveGoalTarget(team, request, channel, [role, { ...role, id: "duplicate" }])).toHaveProperty("error");
    expect(resolveGoalTarget(team, { ...request, roleId: "guild" }, channel, [{ ...role, id: "guild" }])).toHaveProperty("error");
  });

  it.each(["@everyone", "@here", "<@123>", "<@!123>", "<@&123>", "  "])("rejects body %s", body => {
    expect(goalMessage(role.id, body, "nonce")).toBeNull();
  });
});
