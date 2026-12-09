import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { applyMigrations } from "../db/schema.js";
import { TeamsRepo } from "../db/teams-repo.js";
import { TEAM_CARD_SURFACE, resolveTeamCardChannel } from "../shared/team-card-routing.js";
import { testDbPort } from "../../tests/helpers/db.js";
import { SURFACES } from "./team-provision.js";

function makeDb() {
  const db = new Database(":memory:");
  applyMigrations(db);
  return db;
}

describe("resolveTeamCardChannel", () => {
  it("routes each card kind to its provisioned team surface channel", async () => {
    const db = makeDb();
    const repo = new TeamsRepo(testDbPort(db));
    const team = await repo.create({ name: "Alpha", slug: "alpha" });
    const insert = db.prepare("INSERT INTO team_surfaces(team_id, surface, channel_id) VALUES (?, ?, ?)");
    insert.run(team.id, "目標", "chan-goal");
    insert.run(team.id, "AI通知", "chan-direction");
    insert.run(team.id, "management", "chan-management");

    insert.run(team.id, "タスクボード", "chan-board");

    expect(await resolveTeamCardChannel(repo, team.id, "director-plan")).toBe("chan-goal");
    expect(await resolveTeamCardChannel(repo, team.id, "decision-log")).toBe("chan-direction");
    expect(await resolveTeamCardChannel(repo, team.id, "question")).toBe("chan-direction");
    expect(await resolveTeamCardChannel(repo, team.id, "cost-daily")).toBe("chan-direction");
    expect(await resolveTeamCardChannel(repo, team.id, "task-kanban")).toBe("chan-board");
    expect(await resolveTeamCardChannel(repo, team.id, "issue-hypothesis")).toBe("chan-board");
    expect(await resolveTeamCardChannel(repo, team.id, "review")).toBe("chan-direction");
    expect(await resolveTeamCardChannel(repo, team.id, "delay")).toBe("chan-management");
    expect(await resolveTeamCardChannel(repo, team.id, "adjust")).toBe("chan-management");
    db.close();
  });

  it("falls back (null) when the session has no team", async () => {
    const db = makeDb();
    const repo = new TeamsRepo(testDbPort(db));

    expect(await resolveTeamCardChannel(repo, null, "question")).toBeNull();
    expect(await resolveTeamCardChannel(repo, undefined, "director-plan")).toBeNull();
    db.close();
  });

  it("falls back (null) when the surface is not provisioned for the team", async () => {
    const db = makeDb();
    const repo = new TeamsRepo(testDbPort(db));
    const team = await repo.create({ name: "Beta", slug: "beta" });
    // 目標だけプロビジョニング済み — direction を要するカードはフォールバックする。
    db.prepare("INSERT INTO team_surfaces(team_id, surface, channel_id) VALUES (?, '目標', 'chan-goal')").run(team.id);

    expect(await resolveTeamCardChannel(repo, team.id, "decision-log")).toBeNull();
    expect(await resolveTeamCardChannel(repo, team.id, "question")).toBeNull();
    expect(await resolveTeamCardChannel(repo, team.id, "director-plan")).toBe("chan-goal");
    db.close();
  });

  it("keeps the surface mapping aligned with the provisioned surface names", async () => {
    // プロビジョニングされない surface 名へ張ると、 全カードが黙ってフォールバックし続ける。
    // 面の一覧は team-provision.ts の SURFACES が正本。 ここで写しを手書きすると、
    // 面を足したときに片方だけ古くなってこの検査が意味を失う。
    const provisioned = new Set<string>(SURFACES);
    for (const surface of Object.values(TEAM_CARD_SURFACE)) {
      expect(provisioned.has(surface)).toBe(true);
    }
  });
});
