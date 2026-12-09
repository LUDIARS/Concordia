import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SessionsRepo } from "./sessions-repo.js";

async function insert(repo: SessionsRepo, id: string): Promise<void> {
  await repo.insertSession({
    id, provider: "claude-code", repo_path: "C:/repo", repo_origin: null, branch: "main", host: "test",
    started_at: 1_000, last_seen_at: 1_000, transcript_path: null, metadata: null,
  });
}

describe("SessionsRepo.resetAllWsClients", () => {
  it("clears stale counts but keeps sockets that reconnected before the reset", async () => {
    const repo = new SessionsRepo(testDbPort(makeTestDb()));
    await insert(repo, "stale");
    await insert(repo, "reconnected");
    await repo.incrementWsClients("stale");
    await repo.incrementWsClients("reconnected");

    const changes = repo.resetAllWsClients([["reconnected", 1], ["gone", 0]]);

    expect(await changes).toBe(2);
    expect((await repo.findSession("stale"))?.ws_clients).toBe(0);
    expect((await repo.findSession("reconnected"))?.ws_clients).toBe(1);
  });

  it("clears every count when nothing is connected yet", async () => {
    const repo = new SessionsRepo(testDbPort(makeTestDb()));
    await insert(repo, "a");
    await repo.incrementWsClients("a");
    expect(await repo.resetAllWsClients()).toBe(1);
    expect((await repo.findSession("a"))?.ws_clients).toBe(0);
  });
});
