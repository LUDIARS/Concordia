import { beforeEach, describe, expect, it, vi } from "vitest";
import type { ProjectCodeRow } from "../db/project-codes-repo.js";
import { eventBus } from "../events.js";
import { ImplementationToolsService } from "./service.js";

const { classifyWorkspaceCheckout, inspectImplementationRepo, isWithinWorkspace, mainRepositoryKey } = vi.hoisted(() => ({
  classifyWorkspaceCheckout: vi.fn(),
  inspectImplementationRepo: vi.fn(),
  isWithinWorkspace: vi.fn(),
  mainRepositoryKey: vi.fn(),
}));

vi.mock("./repo-context.js", () => ({ classifyWorkspaceCheckout, inspectImplementationRepo, isWithinWorkspace }));
vi.mock("../taskflow/repository-identity.js", () => ({ mainRepositoryKey }));

const row: ProjectCodeRow = {
  code: "Cc",
  project: "Concordia",
  repo_path: "E:/Document/Ars/Concordia",
  repo_origin: "https://github.com/LUDIARS/Concordia.git",
  domain_review: 1,
  github_issue_workflow: 0,
  added_by: "test",
  created_at: 1,
  updated_at: 1,
};

describe("ImplementationToolsService project-code binding", () => {
  beforeEach(() => {
    vi.clearAllMocks();
    isWithinWorkspace.mockResolvedValue(true);
    classifyWorkspaceCheckout.mockResolvedValue("workspace");
    mainRepositoryKey.mockResolvedValue(row.repo_path);
    inspectImplementationRepo.mockResolvedValue({
      repoPath: row.repo_path,
      repoOrigin: row.repo_origin,
      branch: "feat/project-code",
    });
  });

  it("observes a registration on the next bind without recreating the service", async () => {
    const rows: ProjectCodeRow[] = [];
    const commitImplementationBinding = vi.fn().mockReturnValue(true);
    const service = new ImplementationToolsService({
      sessions: {
        findSession: () => ({
          id: "session-1",
          status: "active",
          repo_path: "E:/Document/Ars",
          branch: "main",
          active_repos: "[]",
        }),
        commitImplementationBinding,
      } as never,
      claims: {} as never,
      excubitor: {} as never,
      submitLocalPr: vi.fn(),
      projectCodes: { list: () => rows } as never,
      work: {} as never,
      resolveWorkspaceRoots: () => ["E:/Document/Ars"],
    });

    await expect(service.bind({
      sessionId: "session-1",
      cwd: row.repo_path,
      task: "registry migration",
    })).rejects.toThrow("project/project_not_registered");
    expect(commitImplementationBinding).not.toHaveBeenCalled();

    rows.push(row);
    await expect(service.bind({
      sessionId: "session-1",
      cwd: row.repo_path,
      task: "registry migration",
    })).resolves.toEqual({
      ok: true,
      project_code: "Cc",
      task: "[Cc] registry migration",
      branch: "feat/project-code",
    });
    expect(commitImplementationBinding).toHaveBeenCalledWith(expect.objectContaining({ patch: expect.objectContaining({
      target_project: row.repo_path,
      repo_origin: row.repo_origin,
      active_repos: [row.repo_path],
    }) }));
    // Repository names are not identities: a linked checkout can have any directory name.
    inspectImplementationRepo.mockResolvedValueOnce({
      repoPath: "E:/Document/Ars/renamed-checkout", repoOrigin: row.repo_origin, branch: "feat/new",
    });
    await expect(service.bind({ sessionId: "session-1", cwd: "E:/Document/Ars/renamed-checkout", task: "next" }))
      .resolves.toMatchObject({ project_code: "Cc", branch: "feat/new" });
  });

  // 契約 (contract/lifecycle.ts) は session.task_changed でしか作られない。 bind が出さないと
  // Castra で起動して implement begin で Cc に入ったセッションは契約が作られず編集が全て拒否された。
  it("emits session.task_changed so the session contract is seeded after an implement begin", async () => {
    const session = { id: "session-1", status: "active", repo_path: "E:/Document/Ars", repo_origin: "https://github.com/LUDIARS/Castra.git", branch: "main", active_repos: "[]", current_task: "castra work" };
    const events: unknown[] = [];
    const unsubscribe = eventBus.subscribe((event) => { if (event.type === "session.task_changed") events.push(event); });
    try {
      const service = new ImplementationToolsService({
        sessions: { findSession: () => session, commitImplementationBinding: vi.fn().mockReturnValue(true) } as never,
        claims: {} as never,
        excubitor: {} as never,
        submitLocalPr: vi.fn(),
        projectCodes: { list: () => [row] } as never,
        work: {} as never,
        resolveWorkspaceRoots: () => ["E:/Document/Ars"],
      });
      await service.bind({ sessionId: "session-1", cwd: row.repo_path, task: "federation" });
      expect(events).toEqual([expect.objectContaining({
        type: "session.task_changed",
        session_id: "session-1",
        previous_task: "castra work",
        current_task: "[Cc] federation",
      })]);

      // 同じ task・同じ作業場所への bind し直しでは出さない (契約の再生成を無駄に起こさない)。
      events.length = 0;
      Object.assign(session, { repo_path: row.repo_path, repo_origin: row.repo_origin, current_task: "[Cc] federation" });
      await service.bind({ sessionId: "session-1", cwd: row.repo_path, task: "federation" });
      expect(events).toEqual([]);

      // task が同じでも作業場所 (repo) が変われば契約対象が変わりうるので出す。
      Object.assign(session, { repo_path: "E:/Document/Ars", repo_origin: "https://github.com/LUDIARS/Castra.git" });
      await service.bind({ sessionId: "session-1", cwd: row.repo_path, task: "federation" });
      expect(events).toHaveLength(1);
    } finally {
      unsubscribe();
    }
  });
});

describe("binding failure consistency", () => {
  function fixture() {
    const commit = vi.fn().mockReturnValue(true);
    const notify = vi.fn();
    const service = new ImplementationToolsService({
      sessions: { findSession: () => ({ id: "s", status: "active", repo_path: "/workspace", branch: "main" }),
        commitImplementationBinding: commit } as never,
      claims: {} as never, excubitor: {} as never, submitLocalPr: vi.fn(), work: {} as never,
      projectCodes: { list: () => [row] } as never, resolveWorkspaceRoots: () => ["/workspace"],
      onContextBindingChanged: notify,
    });
    isWithinWorkspace.mockResolvedValue(true);
    classifyWorkspaceCheckout.mockResolvedValue("workspace");
    mainRepositoryKey.mockResolvedValue(row.repo_path.toLowerCase());
    inspectImplementationRepo.mockResolvedValue({ repoPath: row.repo_path, repoOrigin: row.repo_origin, branch: "feat/fix" });
    return { service, commit, notify, input: { sessionId: "s", cwd: row.repo_path, task: "fix" } };
  }
  it("refuses a similar checkout leaf that has no registered canonical identity", async () => {
    const f = fixture();
    mainRepositoryKey.mockResolvedValue("/workspace/concordia-unregistered");
    await expect(f.service.bind(f.input)).rejects.toMatchObject({ reason: "project_not_registered" });
    expect(f.commit).not.toHaveBeenCalled();
  });
  it("binds an external worktree to the registered workspace repository and preserves the actual checkout", async () => {
    const f = fixture();
    const linked = "E:/Document/Outside";
    classifyWorkspaceCheckout.mockResolvedValue("root-worktree");
    inspectImplementationRepo.mockResolvedValue({ repoPath: linked, repoOrigin: row.repo_origin, branch: "feat/fix" });
    await expect(f.service.bind({ ...f.input, cwd: linked })).resolves.toMatchObject({ project_code: "Cc", branch: "feat/fix" });
    expect(f.commit).toHaveBeenCalledWith(expect.objectContaining({ patch: expect.objectContaining({
      repo_path: linked, target_project: row.repo_path,
    }) }));
    classifyWorkspaceCheckout.mockResolvedValue("outside");
    await expect(f.service.bind({ ...f.input, cwd: linked })).rejects.toMatchObject({ reason: "workspace_denied" });
    expect(f.commit).toHaveBeenCalledTimes(1);
  });
  it("reports stale-session refusal without notifying", async () => {
    const f = fixture(); f.commit.mockReturnValue(false);
    await expect(f.service.bind(f.input)).rejects.toMatchObject({ reason: "stale_session", stage: "persistence" });
    expect(f.notify).not.toHaveBeenCalled();
  });
  it("keeps a persistence exception private", async () => {
    const f = fixture(); f.commit.mockImplementation(() => { throw new Error("private database path"); });
    await expect(f.service.bind(f.input)).rejects.toThrow("persistence/persistence_failed");
    expect(f.notify).not.toHaveBeenCalled();
  });
  it("returns committed success when notification must be deferred", async () => {
    const f = fixture(); f.notify.mockImplementation(() => { throw new Error("notification offline"); });
    await expect(f.service.bind(f.input)).resolves.toMatchObject({ ok: true, notification: "deferred" });
    expect(f.commit).toHaveBeenCalledTimes(1);
  });
});

describe("ImplementationToolsService.submitWork routes", () => {
  const session = { id: "session-1", status: "active", repo_path: "E:/Work/Game", repo_origin: "https://github.com/Org/Game.git", branch: "feat/x" };
  const make = (route: string) => {
    const submitGithubPr = vi.fn(async () => ({ submitted: true as const, prUrl: "https://github.com/Org/Game/pull/1", created: true }));
    const submitLocalPr = vi.fn();
    const service = new ImplementationToolsService({
      sessions: { findSession: () => session } as never,
      claims: {} as never,
      excubitor: {} as never,
      submitLocalPr,
      projectCodes: { list: () => [] } as never,
      work: { routeForRepo: () => ({ route }), submitGithubPr } as never,
      resolveWorkspaceRoots: () => ["E:/Work"],
    });
    return { service, submitGithubPr, submitLocalPr };
  };

  it("submits a GitHub Workflow project through push + GitHub PR, not the Revisor local PR", async () => {
    const { service, submitGithubPr, submitLocalPr } = make("github-pr");
    expect(await service.submitWork("session-1")).toMatchObject({ route: { route: "github-pr" }, submitted: true, created: true });
    expect(submitGithubPr).toHaveBeenCalledWith(session);
    expect(submitLocalPr).not.toHaveBeenCalled();
  });

  it("still returns the route without submitting for direct-main and unregistered", async () => {
    for (const route of ["direct-main", "unregistered"]) {
      const { service, submitGithubPr } = make(route);
      expect(await service.submitWork("session-1")).toEqual({ submitted: false, route: { route } });
      expect(submitGithubPr).not.toHaveBeenCalled();
    }
  });
});
