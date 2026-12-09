import { describe, expect, it } from "vitest";
import { createTeamOwnershipSnapshot, type TeamOwnershipSource } from "./team-ownership-snapshot.js";

function source(teams: Array<{ id: string; subsidiary_id: string | null }>): TeamOwnershipSource {
  return {
    find: async (id) => teams.find(team => team.id === id) ?? null,
    listForSubsidiary: async (subsidiaryId) => teams.filter(team => team.subsidiary_id === subsidiaryId),
  };
}

describe("createTeamOwnershipSnapshot", () => {
  it("answers from the snapshot after a refresh, only for the runtime's own teams", async () => {
    const teams = [{ id: "head", subsidiary_id: null }, { id: "child", subsidiary_id: "sub-1" }];
    const headOffice = createTeamOwnershipSnapshot(source(teams), null);
    const subsidiary = createTeamOwnershipSnapshot(source(teams), "sub-1");
    expect(headOffice.owns("head")).toBe(false);
    await headOffice.refresh();
    await subsidiary.refresh();
    expect([headOffice.owns("head"), headOffice.owns("child"), headOffice.owns(null)]).toEqual([true, false, false]);
    expect([subsidiary.owns("head"), subsidiary.owns("child")]).toEqual([false, true]);
  });

  it("learns a team created after the refresh when ownsNow reads it", async () => {
    const teams: Array<{ id: string; subsidiary_id: string | null }> = [];
    const snapshot = createTeamOwnershipSnapshot(source(teams), null);
    await snapshot.refresh();
    teams.push({ id: "new", subsidiary_id: null }, { id: "other", subsidiary_id: "sub-1" });
    expect(snapshot.owns("new")).toBe(false);
    expect(await snapshot.ownsNow("new")).toBe(true);
    expect(snapshot.owns("new")).toBe(true);
    expect(await snapshot.ownsNow("other")).toBe(false);
    expect(await snapshot.ownsNow("missing")).toBe(false);
  });

  it("drops a deleted team on the next read", async () => {
    const teams = [{ id: "gone", subsidiary_id: null }];
    const snapshot = createTeamOwnershipSnapshot(source(teams), null);
    await snapshot.refresh();
    teams.splice(0);
    expect(await snapshot.ownsNow("gone")).toBe(false);
    expect(snapshot.owns("gone")).toBe(false);
  });
});
