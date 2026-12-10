// @spec 新規起動セッションのGitフック
import { execFileSync } from "node:child_process";
import { mkdir, mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SessionsRepo } from "../db/sessions-repo.js";
import { sessionPushCheckRouter } from "./session-push-check.js";
import * as context from "../implementation-tools/repo-context.js";
import type { RevisorRepositoryRecord } from "../pr/revisor-repository-client.js";

afterEach(() => vi.restoreAllMocks());

it("resolves the current workflow on every push consideration instead of trusting startup metadata", async () => {
  const db = makeTestDb();
  try {
    const sessions = new SessionsRepo(testDbPort(db));
    const repoPath = "E:/workspace/repo";
    const repoOrigin = "https://github.com/LUDIARS/Example.git";
    await sessions.insertSession({ id: "fresh-policy", provider: "codex-cli", repo_path: repoPath,
      repo_origin: repoOrigin, branch: "feat/push", host: "fixture", started_at: 1, last_seen_at: 1,
      transcript_path: null, metadata: JSON.stringify({ cc_startup_policy: { fields: { workflow: "github" } } }) });
    vi.spyOn(context, "classifyWorkspaceCheckout").mockResolvedValue("workspace");
    vi.spyOn(context, "inspectImplementationRepo").mockResolvedValue({ repoPath, repoOrigin, branch: "feat/push" });
    let workflow: "github" | "revisor" = "revisor";
    const listRepositories = vi.fn(async (): Promise<RevisorRepositoryRecord[]> => [{
      repository: "LUDIARS/Example", rootPath: repoPath, baseRef: "main", testCases: [], workflow,
    }]);
    const requestWarning = vi.fn();
    const app = sessionPushCheckRouter({ sessions, revisor: { listRepositories },
      workspaceRoots: () => ["E:/workspace"], requestWarning });
    const consider = async () => (await app.request("/fresh-policy/push-check", { method: "POST",
      headers: { "content-type": "application/json" }, body: JSON.stringify({ cwd: repoPath }) })).json();
    expect(await consider()).toMatchObject({ allowed: false, workflow: "revisor" });
    workflow = "github";
    expect(await consider()).toMatchObject({ allowed: true, workflow: "github" });
    expect(listRepositories).toHaveBeenCalledTimes(2);
    expect(requestWarning).not.toHaveBeenCalled();
  } finally { db.close(); }
});

it.each(["approved", "denied", "unavailable", "busy", "rebound", "ended", "remote", "injected", "exception", "root-changed"])(
  "requires a fresh human WARNING and stable binding: %s", async (scenario) => {
    const db = makeTestDb();
    try {
      const sessions = new SessionsRepo(testDbPort(db));
      const origin = "https://github.com/LUDIARS/Example.git";
      await sessions.insertSession({ id: "warning-fixture", provider: "codex-cli", repo_path: "E:/workspace/repo",
        repo_origin: origin, branch: "feat/rewrite", host: "fixture", started_at: 1, last_seen_at: 1,
        transcript_path: null, metadata: null });
      vi.spyOn(context, "classifyWorkspaceCheckout").mockImplementation(async (_cwd, repoPath, roots) =>
        roots.includes(repoPath) ? "workspace-root" : "workspace");
      vi.spyOn(context, "inspectImplementationRepo").mockResolvedValue({ repoPath: "E:/workspace/repo",
        repoOrigin: origin, branch: "feat/rewrite" });
      const repository = { repository: "LUDIARS/Example", rootPath: "E:/workspace/repo", baseRef: "main",
        testCases: [], workflow: "revisor" } as RevisorRepositoryRecord;
      let roots = ["E:/workspace"];
      const requestWarning = vi.fn(async () => {
        if (scenario === "exception") throw new Error("UI unavailable");
        if (scenario === "rebound") await sessions.patchSession("warning-fixture", { branch: "main" });
        if (scenario === "ended") await sessions.setStatus("warning-fixture", "ended", 2, 2);
        if (scenario === "root-changed") roots = ["E:/workspace/repo"];
        return ["denied", "unavailable", "busy"].includes(scenario) ? scenario as "denied" | "unavailable" | "busy" : "approved" as const;
      });
      const app = sessionPushCheckRouter({ sessions, workspaceRoots: () => roots,
        revisor: { listRepositories: async () => [repository] }, requestWarning });
      const response = await app.request("/warning-fixture/push-check", { method: "POST",
        headers: { "content-type": "application/json" }, body: JSON.stringify({ cwd: "E:/workspace/repo", push: {
          remoteName: "origin", remoteUrl: scenario === "remote" ? "https://github.com/Other/Repo.git" : origin,
          updates: [{ localRef: "refs/heads/rewrite", localSha: "a".repeat(40), remoteRef: "refs/heads/main", remoteSha: "b".repeat(40) }],
          ...(scenario === "injected" ? { approved: true } : {}),
        } }) });
      expect(await response.json()).toMatchObject({ allowed: scenario === "approved" });
      expect(requestWarning).toHaveBeenCalledTimes(["remote", "injected"].includes(scenario) ? 0 : 1);
    } finally { db.close(); }
  });

it.each(["unregistered", "github", "revisor", "unavailable", "binding", "workspace-root"])(
  "enforces push policy for %s without a GitHub App", async (scenario) => {
    const db = makeTestDb();
    try {
      const sessions = new SessionsRepo(testDbPort(db));
      await sessions.insertSession({ id: "push-fixture", provider: "codex-cli", repo_path: "E:/workspace/repo",
        repo_origin: "https://github.com/LUDIARS/Example.git", branch: "feat/push", host: "fixture",
        started_at: 1, last_seen_at: 1, transcript_path: null, metadata: null });
      vi.spyOn(context, "classifyWorkspaceCheckout")
        .mockResolvedValue(scenario === "workspace-root" ? "workspace-root" : "workspace");
      vi.spyOn(context, "inspectImplementationRepo").mockResolvedValue({
        repoPath: "E:/workspace/repo", repoOrigin: "https://github.com/LUDIARS/Example.git",
        branch: scenario === "binding" ? "main" : "feat/push",
      } as Awaited<ReturnType<typeof context.inspectImplementationRepo>>);
      const listRepositories = vi.fn(async (): Promise<RevisorRepositoryRecord[]> => {
        if (scenario === "unavailable") throw new Error("registry unavailable");
        return scenario === "github" || scenario === "revisor" ? [{ repository: "LUDIARS/Example",
          rootPath: "E:/workspace/repo", baseRef: "main", testCases: [], workflow: scenario }] : [];
      });
      const app = sessionPushCheckRouter({ sessions, revisor: { listRepositories },
        workspaceRoots: () => [scenario === "workspace-root" ? "E:/workspace/repo" : "E:/workspace"] });
      const response = await app.request("/push-fixture/push-check", { method: "POST",
        headers: { "content-type": "application/json" }, body: JSON.stringify({ cwd: "E:/workspace/repo" }) });
      const allowed = scenario === "unregistered" || scenario === "github";
      expect(await response.json()).toMatchObject({ allowed });
      const events = await sessions.recentEvents("push-fixture", 10);
      expect(events).toHaveLength(1);
      expect(JSON.parse(events[0].payload)).toMatchObject({ allowed });
    } finally { db.close(); }
  });

it("admits only the matching GitHub Workflow worktree of a workspace repository outside the workspace", { timeout: 15_000 }, async () => {
  const parent = await mkdtemp(join(tmpdir(), "concordia-push-worktree-"));
  const db = makeTestDb();
  try {
    const root = join(parent, "Ars");
    const linked = join(parent, "Ars-feature");
    const unrelated = join(parent, "Ars-unrelated");
    await Promise.all([mkdir(root), mkdir(unrelated)]);
    const origin = "https://github.com/LUDIARS/Castra.git";
    const git = (cwd: string, ...args: string[]) => execFileSync("git", ["-C", cwd, ...args], { windowsHide: true });
    git(root, "init", "--initial-branch=main");
    git(root, "remote", "add", "origin", origin);
    git(root, "-c", "user.name=Fixture", "-c", "user.email=fixture@example.test", "-c", "commit.gpgSign=false",
      "-c", "core.hooksPath=.git/fixture-hooks", "commit", "--allow-empty", "-m", "fixture");
    git(root, "worktree", "add", "-b", "feat/castra", linked);
    git(unrelated, "init", "--initial-branch=feat/castra");
    git(unrelated, "remote", "add", "origin", origin);

    const sessions = new SessionsRepo(testDbPort(db));
    const register = (id: string, repoPath: string, branch: string) => sessions.insertSession({
      id, provider: "codex-cli", repo_path: repoPath, repo_origin: origin, branch, host: "fixture",
      started_at: 1, last_seen_at: 1, transcript_path: null, metadata: null,
    });
    await register("linked", linked, "feat/castra");
    await register("wrong-branch", linked, "main");
    await register("root", root, "main");
    await register("unrelated", unrelated, "feat/castra");

    let workflow: "github" | "revisor" = "github";
    const requestWarning = vi.fn();
    const listRepositories = async (): Promise<RevisorRepositoryRecord[]> => [{
      repository: "LUDIARS/Castra", rootPath: root, baseRef: "main", testCases: [], workflow,
    }];
    const app = sessionPushCheckRouter({ sessions, workspaceRoots: () => [root], revisor: { listRepositories }, requestWarning });
    const consider = async (id: string, cwd: string, branch = "feat/castra") => {
      const ref = `refs/heads/${branch}`;
      const response = await app.request(`/${id}/push-check`, {
        method: "POST", headers: { "content-type": "application/json" },
        body: JSON.stringify({ cwd, push: { remoteName: "origin", remoteUrl: origin,
          updates: [{ localRef: ref, remoteRef: ref, localSha: "a".repeat(40), remoteSha: "0".repeat(40) }] } }),
      });
      return response.json();
    };
    expect(await consider("linked", linked)).toMatchObject({ allowed: true, workflow: "github" });
    expect(await consider("wrong-branch", linked)).toMatchObject({ allowed: false });
    expect(await consider("root", root, "main")).toMatchObject({ allowed: false });
    expect(await consider("unrelated", unrelated)).toMatchObject({ allowed: false });
    workflow = "revisor";
    expect(await consider("linked", linked)).toMatchObject({ allowed: false, workflow: "unknown" });
    expect(requestWarning).not.toHaveBeenCalled();
  } finally {
    db.close();
    await rm(parent, { recursive: true, force: true });
  }
});
