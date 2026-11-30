import { describe, expect, it } from "vitest";
import { makeTestDb } from "../../tests/helpers/db.js";
import { SessionsRepo } from "./sessions-repo.js";

function insert(repo: SessionsRepo, id: string): void {
  repo.insertSession({
    id, provider: "claude-code", repo_path: "C:/repo", repo_origin: null, branch: "main", host: "test",
    started_at: 1_000, last_seen_at: 1_000, transcript_path: null, metadata: null,
  });
}

describe("SessionsRepo.resetAllWsClients", () => {
  it("clears stale counts but keeps sockets that reconnected before the reset", () => {
    const repo = new SessionsRepo(makeTestDb());
    insert(repo, "stale");
    insert(repo, "reconnected");
    repo.incrementWsClients("stale");
    repo.incrementWsClients("reconnected");

    const changes = repo.resetAllWsClients([["reconnected", 1], ["gone", 0]]);

    expect(changes).toBe(2);
    expect(repo.findSession("stale")?.ws_clients).toBe(0);
    expect(repo.findSession("reconnected")?.ws_clients).toBe(1);
  });

  it("clears every count when nothing is connected yet", () => {
    const repo = new SessionsRepo(makeTestDb());
    insert(repo, "a");
    repo.incrementWsClients("a");
    expect(repo.resetAllWsClients()).toBe(1);
    expect(repo.findSession("a")?.ws_clients).toBe(0);
  });
});
