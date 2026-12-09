import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { DelegationRepo, type DelegationRunRow } from "./delegation-repo.js";
import { DelegationRunSyncReader } from "./delegation-run-sync-reader.js";

function fixture() {
  const { db, port } = makeTestDbPort();
  return { repo: new DelegationRepo(port), reader: new DelegationRunSyncReader(db) };
}

function createRun(repo: DelegationRepo, id: string, opts: {
  parent?: string | null; child?: string | null; triggeredBy?: string | null; status?: DelegationRunRow["status"];
} = {}): Promise<DelegationRunRow> {
  return repo.createRun({
    id,
    template_id: null,
    call_name: "impl",
    target_provider: "codex",
    parent_session_id: opts.parent ?? null,
    args: {},
    rendered_prompt: "prompt",
    prompt_file_path: "prompt.md",
    spawn_pid: null,
    spawn_command: null,
    triggered_by: opts.triggeredBy ?? null,
    status: opts.status ?? "running",
    child_session_id: opts.child ?? null,
  });
}

describe("DelegationRunSyncReader", () => {
  it("reads runs written through the async port on the same connection", async () => {
    const { repo, reader } = fixture();
    await createRun(repo, "run-1", { parent: "parent", child: "child-1", triggeredBy: "auto-loop:1" });

    expect(reader.findRun("run-1")).toMatchObject({ id: "run-1", parent_session_id: "parent" });
    expect(reader.findRun("missing")).toBeNull();
    expect(reader.findRunByTriggeredBy("auto-loop:1")?.id).toBe("run-1");
    expect(reader.findRunByTriggeredBy("auto-loop:2")).toBeNull();
    expect(reader.findRunByChildSession("child-1")?.id).toBe("run-1");
    expect(reader.findRunByChildSession("child-2")).toBeNull();
  });

  it("returns the same rows as the async repo for parent and child lookups", async () => {
    const { repo, reader } = fixture();
    await createRun(repo, "run-a", { parent: "parent", child: "shared" });
    await createRun(repo, "run-b", { parent: "parent", child: "shared" });
    await createRun(repo, "run-c", { parent: "other" });

    expect(reader.findRunByChildSession("shared")?.id).toBe((await repo.findRunByChildSession("shared"))?.id);
    expect(reader.listRunsByParentSession("parent").map((run) => run.id).sort())
      .toEqual((await repo.listRunsByParentSession("parent")).map((run) => run.id).sort());
    expect(reader.listRunsByParentSession("parent", 1)).toHaveLength(1);
  });

  it("sees a status change made through the port immediately", async () => {
    const { repo, reader } = fixture();
    await createRun(repo, "run-1", { child: "child-1" });
    await repo.updateRunStatus("run-1", "completed");

    expect(reader.findRun("run-1")?.status).toBe("completed");
  });
});
