import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { DelegationRepo, type DelegationRunRow } from "../db/delegation-repo.js";
import type { DbPort } from "../db/port/types.js";
import { openTestPort, useConcordiaPostgres } from "../../tests/helpers/postgres.js";

async function queuedRun(repo: DelegationRepo): Promise<DelegationRunRow> {
  return await repo.createRun({
    template_id: null,
    call_name: "impl-from-design",
    target_provider: "codex",
    args: {},
    rendered_prompt: "prompt",
    prompt_file_path: "/tmp/x.md",
    spawn_pid: null,
    spawn_command: null,
    triggered_by: "test",
    status: "queued",
    child_session_id: null,
    queue_payload_json: null,
  });
}

// spec/feature/delegation-coordination.md §6・spec/design/db-port.md §15.4。 払い出しの SELECT は
// FOR UPDATE SKIP LOCKED なので、 別のトランザクションが行を押さえている間は待たずに次の行を取る。
// 書き込み全体のロック (serializeWrites) を外した口で、 行のロックだけの振る舞いを確かめる。
describe("delegation queue claim on Postgres", () => {
  const database = useConcordiaPostgres();
  let holderPort: DbPort;
  let claimPort: DbPort;
  beforeAll(async () => {
    holderPort = await openTestPort(database.url, { serializeWrites: false });
    claimPort = await openTestPort(database.url, { serializeWrites: false });
  });
  afterAll(async () => {
    await holderPort?.close();
    await claimPort?.close();
  });

  it("skips a row another transaction has locked instead of waiting for it", async () => {
    const repo = new DelegationRepo(claimPort);
    const oldest = await queuedRun(repo);
    const next = await queuedRun(repo);
    const order: string[] = [];
    let markLocked!: () => void;
    const locked = new Promise<void>((resolve) => {
      markLocked = resolve;
    });
    const holder = holderPort.transaction(async (tx) => {
      await tx.query("SELECT id FROM delegation_runs WHERE id = ? FOR UPDATE", [oldest.id]);
      markLocked();
      await tx.query("SELECT pg_sleep(1) AS slept");
      order.push("holder commits");
    }, { mode: "write" });
    await locked;
    const claimed = await repo.claimNextQueuedRun({ owner: "worker-b", now: Date.now(), leaseMs: 60_000, maxConcurrency: 0, activeCount: 0 });
    order.push("claimed");
    await holder;
    expect(claimed?.id).toBe(next.id);
    expect(order).toEqual(["claimed", "holder commits"]);
  });

  it("gives concurrent claims different runs", async () => {
    const repo = new DelegationRepo(claimPort);
    const other = new DelegationRepo(holderPort);
    await holderPort.exec("UPDATE delegation_runs SET status = 'failed' WHERE status IN ('queued', 'launching')");
    const runs = [await queuedRun(repo), await queuedRun(repo), await queuedRun(repo), await queuedRun(repo)];
    const now = Date.now();
    const claims = await Promise.all([
      repo.claimNextQueuedRun({ owner: "worker-a", now, leaseMs: 60_000, maxConcurrency: 0, activeCount: 0 }),
      other.claimNextQueuedRun({ owner: "worker-b", now, leaseMs: 60_000, maxConcurrency: 0, activeCount: 0 }),
      repo.claimNextQueuedRun({ owner: "worker-a", now, leaseMs: 60_000, maxConcurrency: 0, activeCount: 0 }),
      other.claimNextQueuedRun({ owner: "worker-b", now, leaseMs: 60_000, maxConcurrency: 0, activeCount: 0 }),
    ]);
    const ids = claims.map((run) => run?.id).filter((id): id is string => typeof id === "string");
    expect(new Set(ids).size).toBe(ids.length);
    expect(ids.length).toBeGreaterThan(0);
    for (const id of ids) expect(runs.map((run) => run.id)).toContain(id);
  });
});
