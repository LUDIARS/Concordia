import { describe, expect, it } from "vitest";
import { makeTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SqliteAgentInstructionStore } from "../db/agent-instructions-repo.js";
import { InstructionService } from "../agent-instructions/instruction-service.js";
import { CircuitBreakerRepository } from "../management/circuit-breaker-repo.js";
import { CircuitBreakerService } from "../management/circuit-breaker-service.js";
import { MergeReturnRepository, type MergeReturnRecord } from "./merge-return-repository.js";
import { MergeReturnService } from "./merge-return-service.js";
import { mergeReturnInstructionState, projectMergeReturn, type MergeReturnProgressLookups } from "./merge-return-progress.js";
import { ConfluxRepository } from "./repository.js";
import { ConfluxRequests } from "./requests.js";

const sha = (c: string) => c.repeat(40);

function makeFixture() {
  const db = makeTestDb();
  const port = testDbPort(db);
  const buildRepo = new ConfluxRepository(port);
  const returnRepo = new MergeReturnRepository(port);
  const instructions = new InstructionService({ store: new SqliteAgentInstructionStore(port) });
  const breaker = new CircuitBreakerService(new CircuitBreakerRepository(testDbPort(db)), {
    now: () => 1, isCostBlocked: () => false, countManagedRuns: async () => 0,
    postAlert: async () => true, sessionLink: async () => null,
  });
  const service = new MergeReturnService({
    settings: (project) => project === "Cc" ? { platforms: ["windows"], agent: "muse", build: true }
      : project === "Ai" ? { platforms: ["mac"], agent: "muse", build: false } : undefined,
    breaker: (tx) => breaker.on(tx).snapshot(),
    requests: new ConfluxRequests(buildRepo, { canSpawn: async () => null, launch: async () => false, canBuild: () => true }),
    instructions,
  });
  const lookups = (relay?: MergeReturnProgressLookups["relay"]): MergeReturnProgressLookups => ({
    buildStatus: async (key) => buildRepo.buildStatus(key),
    instruction: async (id) => instructions.get(id),
    relay,
  });
  const queue = async (key: string, project: "Cc" | "Ai", commit: string): Promise<MergeReturnRecord> => {
    expect(await service.observe(key, { project_code: project, merge_commit_sha: commit, branch: "main" }, `LUDIARS/${project}`)).toBe("queued");
    return (await returnRepo.find(key))!;
  };
  return { instructions, lookups, queue };
}

describe("merge return progress projection", () => {
  it("keeps the queued intake and projects each linked agent-build instruction as done, failed, waiting, running or unknown", async () => {
    const { instructions, lookups, queue } = makeFixture();
    const done = await queue("done", "Ai", sha("1"));
    const failed = await queue("failed", "Ai", sha("2"));
    const waiting = await queue("waiting", "Ai", sha("3"));
    const running = await queue("running", "Ai", sha("4"));
    await instructions.recordResult(done.instruction_id!, { agent: "muse", status: "done", summary: "secret summary" });
    await instructions.recordResult(failed.instruction_id!, { agent: "muse", status: "failed", summary: "secret failure" });
    await instructions.ack(running.instruction_id!, "muse");
    const unknown = { ...await queue("unknown", "Ai", sha("5")), instruction_id: "missing-instruction" };

    const views = await Promise.all([done, failed, waiting, running, unknown].map((record) => projectMergeReturn(record, lookups())));
    expect(views.map((v) => [v.status, v.build_mode, v.build_status, v.instruction_state])).toEqual([
      ["queued", "agent", null, "done"],
      ["queued", "agent", null, "failed"],
      ["queued", "agent", null, "waiting"],
      ["queued", "agent", null, "running"],
      ["queued", "agent", null, "unknown"],
    ]);
    expect(views[0].instruction_finished_at).toEqual(expect.any(String));
    expect(views[2].instruction_finished_at).toBeNull();
    // The projection never exposes the instruction body or result text.
    expect(JSON.stringify(views)).not.toMatch(/secret|取得・ビルド/);
  });

  it("keeps the Conflux build status apart from the instruction state", async () => {
    const { instructions, lookups, queue } = makeFixture();
    const record = await queue("cc", "Cc", sha("6"));
    await instructions.recordResult(record.instruction_id!, { agent: "muse", status: "done", summary: "ok" });
    const view = await projectMergeReturn(record, lookups());
    expect(view).toMatchObject({ status: "queued", build_mode: "conflux", build_status: "queued", instruction_state: "done" });
    expect(view.build_key).not.toBeNull();
  });

  it("adds only the relay states for finished instructions and treats lookup failures as unknown", async () => {
    const { instructions, lookups, queue } = makeFixture();
    const done = await queue("relayed", "Ai", sha("7"));
    const waiting = await queue("pending", "Ai", sha("8"));
    await instructions.recordResult(done.instruction_id!, { agent: "muse", status: "done", summary: "ok" });
    const relay = (id: string) => ({ voluptasState: "saved", announceState: "delivered", voluptasId: "v-1", error: `boom ${id}` });
    expect((await projectMergeReturn(done, lookups(relay))).relay).toEqual({ voluptas_state: "saved", announce_state: "delivered" });
    expect((await projectMergeReturn(waiting, lookups(relay))).relay).toBeNull();
    expect((await projectMergeReturn(done, lookups(() => { throw new Error("relay down"); }))).relay).toBeNull();
    expect((await projectMergeReturn(done, { ...lookups(), instruction: () => { throw new Error("db"); } })).instruction_state).toBe("unknown");
  });

  it("reports no instruction state for skipped records without an instruction", () => {
    expect(mergeReturnInstructionState(null, null)).toBeNull();
    expect(mergeReturnInstructionState("x", { status: "weird", finishedAt: null })).toBe("unknown");
  });
});
