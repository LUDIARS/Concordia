/**
 * teams-webui のチームフィルタ read model (sessions / harness_rules) の回帰テスト。
 */

import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { applyMigrations } from "./schema.js";
import { HarnessRulesRepo } from "./harness-rules-repo.js";
import { SessionsRepo } from "./sessions-repo.js";
import { testDbPort } from "../../tests/helpers/db.js";

function makeDb(): Database.Database {
  const db = new Database(":memory:");
  applyMigrations(db);
  return db;
}

async function seedSession(repo: SessionsRepo, id: string, teamId: string | null): Promise<void> {
  await repo.insertSession({
    id,
    provider: "claude-code",
    repo_path: "E:/repo",
    repo_origin: "LUDIARS/repo",
    branch: "feat/x",
    host: "host",
    started_at: 1,
    last_seen_at: 1,
    transcript_path: null,
    metadata: null,
    team_id: teamId,
  });
}

describe("SessionsRepo.listSessions team filter", () => {
  it("returns only the sessions owned by the team", async () => {
    const db = makeDb();
    const repo = new SessionsRepo(testDbPort(db));
    await seedSession(repo, "s-team", "team-1");
    await seedSession(repo, "s-other", "team-2");
    await seedSession(repo, "s-none", null);

    expect((await repo.listSessions({ team_id: "team-1" })).map((s) => s.id)).toEqual(["s-team"]);
    expect((await repo.listSessions({})).length).toBe(3);
    db.close();
  });
});

describe("HarnessRulesRepo.list team scope", () => {
  it("merges global rules with the team's own rules", async () => {
    const db = makeDb();
    const repo = new HarnessRulesRepo(testDbPort(db));
    const global = await repo.create({ kind: "block", description: "global rule" });
    const mine = await repo.create({ kind: "allow", description: "team rule", team_id: "team-1" });
    await repo.create({ kind: "block", description: "other team rule", team_id: "team-2" });

    const scoped = await repo.list({ includeDisabled: true, teamId: "team-1" });
    expect(scoped.map((rule) => rule.id).sort()).toEqual([global.id, mine.id].sort());
    db.close();
  });

  it("still lists everything when no team is given", async () => {
    const db = makeDb();
    const repo = new HarnessRulesRepo(testDbPort(db));
    await repo.create({ kind: "block", description: "global rule" });
    await repo.create({ kind: "allow", description: "team rule", team_id: "team-1" });

    expect((await repo.list({ includeDisabled: true })).length).toBe(2);
    db.close();
  });
});
