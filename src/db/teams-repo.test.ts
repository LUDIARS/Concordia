import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { applyMigrations } from "./schema.js";
import { TeamsRepo } from "./teams-repo.js";
import { testDbPort } from "../../tests/helpers/db.js";

describe("TeamsRepo", () => {
  it("stores typed team ownership and updates the slug", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const team = await repo.create({
      name: "BetaGame",
      slug: "makai-nui",
      settings: { visibility: "private" },
    });
    await repo.setRepos(team.id, ["LUDIARS/BetaGame"]);

    expect(await repo.repos(team.id)).toEqual(["LUDIARS/BetaGame"]);
    expect((await repo.patch(team.id, { slug: "makai-nui-unity" }))?.slug).toBe("makai-nui-unity");
    db.close();
  });

  it("separates head-office and subsidiary teams, including repo lookup", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const head = await repo.create({ name: "Head", slug: "head" });
    const child = await repo.create({ name: "Child", slug: "child", subsidiary_id: "sub-1" });
    await repo.setRepos(head.id, ["LUDIARS/shared"]);
    await repo.setRepos(child.id, ["LUDIARS/shared"]);

    expect((await repo.listForSubsidiary(null)).map((team) => team.id)).toEqual([head.id]);
    expect((await repo.listForSubsidiary("sub-1")).map((team) => team.id)).toEqual([child.id]);
    expect((await repo.forRepo("LUDIARS/shared")).map((team) => team.id)).toEqual([head.id]);
    expect((await repo.forRepo("LUDIARS/shared", "sub-1")).map((team) => team.id)).toEqual([child.id]);
    db.close();
  });

  it("moves a repository assignment without leaving the old origin behind", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const team = await repo.create({ name: "MoveTeam", slug: "move-team" });
    const second = await repo.create({ name: "SecondTeam", slug: "second-team" });
    await repo.assignRepoToTeams("LUDIARS/OldName", [team.id, second.id]);

    await repo.moveRepoAssignment("ludiars/oldname", "LUDIARS/NewName");

    expect(await repo.repos(team.id)).toEqual(["LUDIARS/NewName"]);
    expect(await repo.repos(second.id)).toEqual(["LUDIARS/NewName"]);
    expect(await repo.forRepo("LUDIARS/OldName")).toEqual([]);
    db.close();
  });

  it("resolves a team surface channel_id and returns null when unprovisioned", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const team = await repo.create({ name: "SurfaceTeam", slug: "surface-team" });

    expect(await repo.surfaceChannelId(team.id, "direction")).toBeNull();

    db.prepare("INSERT INTO team_surfaces(team_id, surface, channel_id) VALUES (?, 'direction', 'chan-1')").run(team.id);
    expect(await repo.surfaceChannelId(team.id, "direction")).toBe("chan-1");
  });

  it("suspends and resumes a team, and listActive excludes suspended teams", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const idle = await repo.create({ name: "IdleTeam", slug: "idle-team" });
    const busy = await repo.create({ name: "BusyTeam", slug: "busy-team" });

    expect(idle.suspended_at).toBeNull();
    const suspended = await repo.setSuspended(idle.id, true);
    expect(suspended?.suspended_at).toEqual(expect.any(Number));
    expect((await repo.listActive()).map((t) => t.id)).toEqual([busy.id]);
    expect((await repo.list()).map((t) => t.id).sort()).toEqual([busy.id, idle.id].sort());

    // 冪等: 同じ状態への set は suspended_at を動かさない。
    expect((await repo.setSuspended(idle.id, true))?.suspended_at).toBe(suspended?.suspended_at);

    const resumed = await repo.setSuspended(idle.id, false);
    expect(resumed?.suspended_at).toBeNull();
    expect((await repo.listActive()).length).toBe(2);

    expect(await repo.setSuspended("team_missing", true)).toBeNull();
    db.close();
  });

  it("claims an audit post dedupe key exactly once", async () => {
    const db = new Database(":memory:");
    applyMigrations(db);
    const repo = new TeamsRepo(testDbPort(db));
    const team = await repo.create({ name: "DedupeTeam", slug: "dedupe-team" });

    expect(await repo.claimAuditPost("created:team-1", team.id)).toBe(true);
    expect(await repo.claimAuditPost("created:team-1", team.id)).toBe(false);
    expect(await repo.claimAuditPost("changed:team-1:2", team.id)).toBe(true);
  });
});
