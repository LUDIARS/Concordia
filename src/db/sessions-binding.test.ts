import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SessionsRepo } from "./sessions-repo.js";

async function fixture() {
  const db = makeTestDb();
  const repo = new SessionsRepo(testDbPort(db));
  await repo.insertSession({ id: "fixture", provider: "codex-cli", repo_path: "/workspace", repo_origin: null,
    branch: "main", host: "test", started_at: 1, last_seen_at: 1, transcript_path: null,
    metadata: JSON.stringify({ unrelated: "preserved" }) });
  const expected = (await repo.findSession("fixture"))!;
  const input = { expected, patch: { current_task: "[AC] projection", branch: "feat/projection",
    repo_path: "/workspace/ac-worktree", repo_origin: "https://github.com/example/ac.git",
    target_project: "/workspace/ac", active_repos: ["/workspace/ac-worktree"] },
    metadata: { explicit: "new-binding" }, event: { ts: 2, payload: { project_code: "AC" } } };
  return { db, repo, input };
}
describe("atomic implementation binding", () => {
  it("saves binding, metadata and evidence together", async () => {
    const { repo, input } = await fixture();
    expect(await repo.commitImplementationBinding(input)).toBe(true);
    expect(await repo.findSession("fixture")).toMatchObject({ repo_path: input.patch.repo_path,
      current_task: input.patch.current_task, branch: input.patch.branch });
    expect(JSON.parse((await repo.findSession("fixture"))!.metadata!)).toEqual({ unrelated: "preserved", explicit: "new-binding" });
    expect(await repo.recentEvents("fixture")).toHaveLength(1);
  });
  it("rolls back all fields when saving evidence fails", async () => {
    const { db, repo, input } = await fixture();
    db.exec("CREATE TRIGGER reject_bind_event BEFORE INSERT ON session_events BEGIN SELECT RAISE(ABORT, 'fixture failure'); END;");
    await expect(repo.commitImplementationBinding(input)).rejects.toThrow("fixture failure");
    expect(await repo.findSession("fixture")).toEqual(input.expected);
    expect(await repo.recentEvents("fixture")).toEqual([]);
  });
  it.each(["repo_path", "branch", "current_task"] as const)("does not overwrite newer %s", async (field) => {
    const { repo, input } = await fixture();
    await repo.patchSession("fixture", { [field]: "newer" });
    const before = await repo.findSession("fixture");
    expect(await repo.commitImplementationBinding(input)).toBe(false);
    expect(await repo.findSession("fixture")).toEqual(before);
    expect(await repo.recentEvents("fixture")).toEqual([]);
  });
  it("does not revive an ended session", async () => {
    const { db, repo, input } = await fixture();
    db.prepare("UPDATE sessions SET status='ended' WHERE id=?").run("fixture");
    expect(await repo.commitImplementationBinding(input)).toBe(false);
    expect((await repo.findSession("fixture"))!.status).toBe("ended");
  });
});
