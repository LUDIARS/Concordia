import { expect, it, vi } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SqliteAgentInstructionStore } from "../db/agent-instructions-repo.js";
import { InstructionService, type RegisterInput, type RegisterResult } from "../agent-instructions/instruction-service.js";
import { CircuitBreakerRepository } from "../management/circuit-breaker-repo.js";
import { CircuitBreakerService } from "../management/circuit-breaker-service.js";
import { MergeReturnRepository } from "./merge-return-repository.js";
import { MergeReturnService } from "./merge-return-service.js";
import { createMergeObserver } from "./merge-observer.js";
import type { RevisorLocalPr } from "../pr/revisor-local-pr-types.js";
import { ConfluxRepository } from "./repository.js";
import { ConfluxRequests } from "./requests.js";
import { startConfluxWorker } from "./worker.js";
import { readConfluxConfig } from "./config.js";
import { mergeReturnInstruction } from "./merge-return-instruction.js";
import { mergeReturnBuildMode } from "./merge-return-repository.js";

const target = { project_code: "Cc", merge_commit_sha: "a".repeat(40), branch: "main" };

function makeFixture(options: { canBuild?: boolean } = {}) {
  const db = makeTestDb();
  const port = testDbPort(db);
  const buildRepo = new ConfluxRepository(port);
  const returnRepo = new MergeReturnRepository(port);
  const instructions = new InstructionService({ store: new SqliteAgentInstructionStore(port) });
  const breaker = new CircuitBreakerService(new CircuitBreakerRepository(testDbPort(db)), {
    now: () => 1, isCostBlocked: () => false, countManagedRuns: async () => 0,
    postAlert: async () => true, sessionLink: async () => null,
  });
  /** register: 登録を差し替える (失敗させる・記録する)。 inner は本物の登録 (同じトランザクション)。 */
  type Register = (input: RegisterInput, inner: (input: RegisterInput) => Promise<RegisterResult>) => Promise<RegisterResult>;
  const service = (register?: Register) => new MergeReturnService({
    settings: (project) => project === "Cc" ? { platforms: ["windows"], agent: "muse", build: true }
      : project === "Ai" ? { platforms: ["mac"], agent: "muse", build: false } : undefined,
    breaker: (tx) => breaker.on(tx).snapshot(),
    requests: new ConfluxRequests(buildRepo, { canSpawn: async () => null, launch: async () => false, canBuild: () => options.canBuild ?? true }),
    instructions: {
      registerInTransaction: (work) => instructions.registerInTransaction((tx, inner) =>
        work(tx, register ? (input) => register(input, inner) : inner)),
    },
  });
  return { buildRepo, returnRepo, instructions, breaker, service };
}

it("uses the confirmed merge observation without a Conflux hook and suppresses duplicate builds and instructions", async () => {
  const { buildRepo, returnRepo, instructions, service } = makeFixture();
  const mergeReturn = service();
  const head = "b".repeat(40);
  // この場面は合流の観測だけを見る。 worker には build を取り出させない (後で直接取り出して中身を確かめる)。
  const observeOnly: Parameters<typeof startConfluxWorker>[0] = {
    recoverBuilds: () => buildRepo.recoverBuilds(),
    claimBuild: async () => null,
    finishBuild: (job, state, summary) => buildRepo.finishBuild(job, state, summary),
    hasHook: (key) => buildRepo.hasHook(key),
    enqueue: (event) => buildRepo.enqueue(event),
    pendingHooks: (now) => buildRepo.pendingHooks(now),
    finishHook: (key, now, retry, reason) => buildRepo.finishHook(key, now, retry, reason),
  };
  const worker = startConfluxWorker(observeOnly, {
    integrations: ["one", "two"].map((id) => ({
      prId: id, decisionId: id, projectCode: "Cc", repository: "LUDIARS/Concordia", commit: head,
    })),
    pullRequest: async (id) => ({ id, status: "merged", repository: "LUDIARS/Concordia", headSha: head,
      mergeCommitSha: target.merge_commit_sha, baseRef: target.branch }),
    onMerged: async (binding, pr) => {
      await mergeReturn.observe(binding.prId, { project_code: binding.projectCode, merge_commit_sha: pr.mergeCommitSha!, branch: pr.baseRef! });
      return true;
    },
    runBuild: () => Promise.reject(new Error("the worker does not take builds in this scenario")),
    hook: null, warn: () => {}, intervalMs: 60_000,
  });
  worker.tick();
  await expect.poll(async () => (await returnRepo.recent()).length).toBe(2);
  await worker.stop();
  const freshService = service();
  expect(await freshService.observe("one", target)).toBeNull();
  expect((await returnRepo.recent()).map(({ status }) => status)).toEqual(["duplicate", "queued"]);
  const job = await buildRepo.claimBuild();
  expect(job).toMatchObject({ commit: target.merge_commit_sha, branch: "main", platforms: ["windows"] });
  expect(await buildRepo.claimBuild()).toBeNull();
  expect(await instructions.poll("muse", "pending", 10)).toEqual([expect.objectContaining({
    type: "playtest", params: { ...target, dedupe_key: job?.dedupe_key },
  })]);
});

it("persists a breaker trip reason and disabled observations without a build or instruction", async () => {
  const { buildRepo, returnRepo, instructions, breaker, service } = makeFixture();
  await breaker.trip(null);
  const mergeReturn = service();
  expect(await mergeReturn.observe("closed", target)).toBe("breaker_open");
  expect(await mergeReturn.observe("disabled", { ...target, project_code: "Other" })).toBe("disabled");
  expect(await returnRepo.recent()).toEqual([
    expect.objectContaining({ status: "disabled" }),
    expect.objectContaining({ status: "breaker_open", reason: "manual" }),
  ]);
  expect(await buildRepo.claimBuild()).toBeNull();
  expect(await instructions.poll("muse", "pending", 10)).toEqual([]);
});

it("rolls back the build receipt and retries the observation if Muse registration fails", async () => {
  const { buildRepo, returnRepo, service } = makeFixture();
  await expect(service(async () => { throw new Error("could not save instruction"); }).observe("one", target)).rejects.toThrow();
  expect(await returnRepo.recent()).toEqual([]);
  expect(await buildRepo.claimBuild()).toBeNull();
  expect(await service().observe("one", target)).toBe("queued");
});

it("discovers new registered project merges and does not replay older PRs after restart", async () => {
  const { returnRepo, service } = makeFixture();
  const project = { code: "Cc", repo_origin: "https://github.com/LUDIARS/Concordia.git" };
  const since = Date.UTC(2026, 10, 21);
  const fresh: RevisorLocalPr = {
    id: "new", number: 1, repository: "LUDIARS/Concordia", status: "merged", checkStatus: "test_ok",
    headSha: "b".repeat(40), mergeCommitSha: target.merge_commit_sha, baseRef: "main", headRef: "feature",
    author: "fixture", title: "Merge", createdAt: "", updatedAt: new Date(since + 1).toISOString(),
  };
  const stale = { ...fresh, id: "old", updatedAt: new Date(since - 1).toISOString() };
  const pullRequest = vi.fn(async () => fresh);
  const listMerges = vi.fn(async () => [stale, { ...fresh, baseRef: "" }]);
  const observation = (enabledAt: Map<string, number>) => createMergeObserver({
    enabledAt, repository: returnRepo, service: service(), pullRequest, listMerges, report: () => {},
    projects: { list: () => [project], findByRepoOrigin: () => project },
  });
  const signal = new AbortController().signal;
  await observation(await returnRepo.syncEnabledProjects(["Cc"], since)).discover?.(signal);
  await observation(await returnRepo.syncEnabledProjects(["Cc"], since + 10_000)).discover?.(signal);
  expect(listMerges.mock.calls).toEqual([[since], [since]]);
  expect(pullRequest.mock.calls).toEqual([["new"]]);
  expect(await returnRepo.recent()).toEqual([expect.objectContaining({ ...target, status: "queued" })]);
});

const agentTarget = { project_code: "Ai", merge_commit_sha: "c".repeat(40), branch: "main" };

it("queues only the Muse instruction for build:false projects without requiring a Conflux build runner", async () => {
  const { buildRepo, returnRepo, instructions, service } = makeFixture({ canBuild: false });
  const issued: string[] = [];
  const recording = service(async (input, inner) => {
    const registered = await inner(input);
    issued.push(registered.dedupeKey);
    return registered;
  });
  expect(await recording.observe("one", agentTarget, "LUDIARS/Amicii")).toBe("queued");
  // CC-INST-INV-11: the merge return key wins over a Cc-issued token.
  expect(issued).toEqual([`merge-return:Ai:${agentTarget.merge_commit_sha}`]);
  expect(await service().observe("two", agentTarget, "LUDIARS/Amicii")).toBe("duplicate");
  expect(await buildRepo.claimBuild()).toBeNull();
  const pending = await instructions.poll("muse", "pending", 10);
  expect(pending).toEqual([expect.objectContaining({
    type: "playtest",
    params: { ...agentTarget, repository: "LUDIARS/Amicii", dedupe_key: `merge-return:Ai:${agentTarget.merge_commit_sha}`, build: "agent" },
  })]);
  expect(pending[0].body).toContain("自分の環境で取得・ビルドしてから遊び");
  expect(pending[0].body).toContain("iMac の画面でゲームを実際に操作");
  expect(pending[0].body).toContain("PLAYTEST_SPEC.md");
  expect(pending[0].body).toContain('detail.played_on = "imac-gui"');
  expect(pending[0].body).toContain("detail.player_view");
  const [duplicate, queued] = await returnRepo.recent();
  expect(queued).toMatchObject({ status: "queued", build_key: null, instruction_id: pending[0].id });
  expect([mergeReturnBuildMode(queued), mergeReturnBuildMode(duplicate)]).toEqual(["agent", null]);
});

it("keeps the iMac instructions scoped to Amicii's Muse self-build playtest", () => {
  const variants = [
    mergeReturnInstruction(target, "key", false, null, "muse"),
    mergeReturnInstruction(agentTarget, "key", true, null, "muse"),
    mergeReturnInstruction(agentTarget, "key", false, null, "dots"),
  ];
  for (const instruction of variants) {
    expect(instruction.body).not.toMatch(/imac-gui|detail\.player_view/);
  }
});

it("skips both the build and the instruction for build:false projects while the breaker is open", async () => {
  const { buildRepo, returnRepo, instructions, breaker, service } = makeFixture({ canBuild: false });
  await breaker.trip(null);
  expect(await service().observe("one", agentTarget, "LUDIARS/Amicii")).toBe("breaker_open");
  expect(await returnRepo.recent()).toEqual([expect.objectContaining({ status: "breaker_open", reason: "manual" })]);
  expect(await buildRepo.claimBuild()).toBeNull();
  expect(await instructions.poll("muse", "pending", 10)).toEqual([]);
});

it("keeps requiring a build runner when build is left at its default", async () => {
  const { returnRepo, instructions, service } = makeFixture({ canBuild: false });
  expect(await service().observe("one", target, "LUDIARS/Concordia")).toBe("build_rejected");
  expect(await returnRepo.recent()).toEqual([expect.objectContaining({ status: "build_rejected", reason: "build_not_enabled" })]);
  expect(await instructions.poll("muse", "pending", 10)).toEqual([]);
  expect(mergeReturnBuildMode({ status: "queued", build_key: "merge-return:Cc:x" })).toBe("conflux");
});

it("validates the build flag of CONCORDIA_MERGE_PLAYTEST_RETURN and defaults it to true", () => {
  const env = (value: unknown) => ({ CONCORDIA_MERGE_PLAYTEST_RETURN: JSON.stringify(value) });
  expect(readConfluxConfig(env({ Cc: { platforms: ["windows"] }, Ai: { platforms: ["mac"], agent: "muse", build: false } })).mergeReturns)
    .toEqual({ Cc: { platforms: ["windows"], agent: "muse", build: true }, Ai: { platforms: ["mac"], agent: "muse", build: false } });
  expect(() => readConfluxConfig(env({ Ai: { platforms: ["mac"], build: "no" } }))).toThrow("Invalid CONCORDIA_MERGE_PLAYTEST_RETURN");
});

it("agent ingenium は指令を出さずに queued を記録し、 保存の後に台帳の記録を知らせる (CC-RET-INV-08)", async () => {
  const { buildRepo, returnRepo, instructions, breaker } = makeFixture({ canBuild: false });
  const recorded: Array<{ status: string; instruction_id: string | null }> = [];
  const mergeReturn = new MergeReturnService({
    settings: (project) => project === "ICE" ? { platforms: ["windows"], agent: "ingenium", build: false } : undefined,
    breaker: (tx) => breaker.on(tx).snapshot(),
    requests: new ConfluxRequests(buildRepo, { canSpawn: async () => null, launch: async () => false, canBuild: () => false }),
    instructions,
    onRecorded: (record) => recorded.push(record),
  });
  const ice = { project_code: "ICE", merge_commit_sha: "c".repeat(40), branch: "mtdev" };
  expect(await mergeReturn.observe("ice-1", ice, "MELPOT/ICEUnityProjects")).toBe("queued");
  expect(await mergeReturn.observe("ice-2", ice, "MELPOT/ICEUnityProjects")).toBe("duplicate");
  expect(await mergeReturn.observe("ice-1", ice, "MELPOT/ICEUnityProjects")).toBeNull();
  expect(await instructions.poll("muse", "pending", 10)).toEqual([]);
  expect(await instructions.poll("dots", "pending", 10)).toEqual([]);
  expect(recorded).toEqual([
    expect.objectContaining({ status: "queued", instruction_id: null, observation_key: "ice-1" }),
    expect.objectContaining({ status: "duplicate", observation_key: "ice-2" }),
  ]);
  expect((await returnRepo.recent()).map(({ status }) => status)).toEqual(["duplicate", "queued"]);
});

it("CONCORDIA_MERGE_PLAYTEST_RETURN の agent に ingenium を書ける", () => {
  const config = readConfluxConfig({ CONCORDIA_MERGE_PLAYTEST_RETURN: JSON.stringify({ ICE: { platforms: ["windows"], agent: "ingenium", build: false } }) });
  expect(config.mergeReturns.ICE).toEqual({ platforms: ["windows"], agent: "ingenium", build: false });
});
