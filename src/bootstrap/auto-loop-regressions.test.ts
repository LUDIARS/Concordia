import Database from "better-sqlite3";
import { expect, it, vi } from "vitest";
import { AutoLoopRepository } from "../auto-loop/repository.js";
import { testDbPort } from "../../tests/helpers/db.js";
import { ASSERTION_FAILURE, regressionPrompt } from "../auto-loop/regression-prompt.js";
import type { RegressionJob, RegressionSource, TestArtifact } from "../auto-loop/regression-repository.js";
import type { DelegationRunRow } from "../db/delegation-repo.js";
import type { RevisorLocalPr } from "../pr/revisor-client.js";
import { createRegressionMaintenance } from "./auto-loop-regressions.js";

it("groups Revisor merges from all authors and excludes maintenance PRs and adjacent days", async () => {
  const db = new Database(":memory:");
  const clock = vi.spyOn(Date, "now").mockReturnValue(Date.parse("2026-12-02T19:00:00Z"));
  try {
    const repository = new AutoLoopRepository(testDbPort(db));
    await repository.setEnabled("Cc", true);
    const project = {
      code: "Cc", project: "Concordia", repo_path: "/cc", repo_origin: "owner/repo",
      domain_review: 0, github_issue_workflow: 0, added_by: "", created_at: 0, updated_at: 0,
    };
    const pr: RevisorLocalPr = {
      id: "auto", number: 1, repository: "owner/repo", title: "auto-loop implementation",
      author: "agent", status: "merged", checkStatus: "test_ok", headRef: "feat/auto",
      baseRef: "main", headSha: "b".repeat(40), mergeCommitSha: "a".repeat(40),
      createdAt: "2026-12-01T19:00:00Z", updatedAt: "2026-12-02T18:59:59Z", sessionId: "auto",
    };
    const findRunByChildSession = vi.fn(async (session: string) => ({
      triggered_by: session === "auto" ? "auto-loop:actio:task" : "auto-loop-regression:some-job",
    }) as DelegationRunRow);
    const listMergedLocalPrFactsSince = vi.fn(async () => [
      pr, pr,
      { ...pr, id: "human", sessionId: null, title: "human implementation" },
      { ...pr, id: "maintenance", sessionId: "maintenance" },
      { ...pr, id: "today", updatedAt: "2026-12-02T19:00:00Z" },
      { ...pr, id: "other", repository: "other/repo" },
    ]);
    const invoke = vi.fn(async () => ({ ok: false as const, error: "lost receipt" }));
    const maintenance = createRegressionMaintenance({
      projects: { findByCode: () => project, findByRepoOrigin: origin => origin === "owner/repo" ? project : null },
      tasks: { create: vi.fn() },
      delegation: { invoke, invokeDefinition: vi.fn() },
      runs: { findRun: async () => null, findRunByChildSession },
      sessions: { findSession: vi.fn() },
      revisor: { listMergedLocalPrFactsSince, getLocalPrDetail: vi.fn(), findLocalPrByBranch: vi.fn() },
      submittedPrId: () => null,
      linkedBindings: async () => [{
        repoPath: "/cc", project: "Concordia", projectId: "project", ownerId: "actio-local",
        authMode: "loopback", subsidiaryId: null, teamId: null,
      }],
      warn: vi.fn(),
    }, repository, () => ({ limit: 1, globalLimit: 1, globalUsed: 0 }), () => ({ days: 7, runs: 7 }));

    await maintenance.run(() => true);
    expect(listMergedLocalPrFactsSince).toHaveBeenCalledExactlyOnceWith(Date.parse("2026-12-01T19:00:00Z"), true);
    expect((await repository.regressions.current())[0].merges).toEqual([
      expect.objectContaining({ id: "auto", reference: "actio:task" }),
      expect.objectContaining({ id: "human", reference: null }),
    ]);
    expect(invoke).toHaveBeenCalledExactlyOnceWith(expect.objectContaining({
      scheduled_run_queue: true, task_binding: "caller",
      args: expect.objectContaining({ task: expect.stringContaining("human implementation") }),
    }));
  } finally {
    clock.mockRestore();
    db.close();
  }
});

it("limits the daily run and removal instructions to the registered test artifact", () => {
  const source: RegressionSource & { artifact: TestArtifact } = {
    sourceDay: "2026-12-02", project: "Cc", repoPath: "/cc", origin: "owner/repo",
    merges: [], artifact: { paths: ["src/temporary.test.ts"] },
  };
  const job: RegressionJob = {
    stage: "run", key: "run", runId: "run-id", regressionId: "batch", day: "2026-12-03", reservedAt: 0,
  };
  const run = regressionPrompt(job, source);
  expect(run).toContain('["src/temporary.test.ts"] のみ');
  expect(run).toContain(ASSERTION_FAILURE);
  expect(run).toContain("2026-12-03");
  const remove = regressionPrompt({ ...job, stage: "remove" }, source);
  expect(remove).toContain('.concordia/auto-loop-regressions/batch.json と宣言済みファイル ["src/temporary.test.ts"] のみ');
  expect(remove).toContain("Revisor local PR を一件");
});
