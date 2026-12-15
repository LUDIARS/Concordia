import Database from "better-sqlite3";
import { afterEach, describe, expect, it, vi } from "vitest";
import { confluxIntegrationMigration } from "../db/conflux-integration-migration.js";
import { gen5MergeReturnMigration } from "../db/gen5-merge-return-migration.js";
import { optionalKey, requireKey, requireKind, requireProject, requireText, SUMMARY_LIMIT } from "../management/domain.js";
import { testDbPort } from "../../tests/helpers/db.js";
import { ConfluxRepository } from "./repository.js";
import { ConfluxRequests } from "./requests.js";
import { confluxSpawnEvent, type SpawnLaunchOutcome } from "./spawn-ledger.js";

const databases: Database.Database[] = [];
afterEach(() => { for (const db of databases.splice(0)) db.close(); });

const spawn = {
  idempotency_key: "request:1", project_code: "Cc", destination: { kind: "discord" as const, address: { guild_id: "10000", channel_id: "10001" } },
  selection: { projectCode: "Cc", tide: "fast", variant: "debug", baseBranch: "evolution/fast/debug", workBranch: "feature/fast/debug/first" },
  title: "Example", brief: "Implement the flow", requested_by: "user", source_comments: [],
};

function requests(launch: () => Promise<boolean>, onLaunched: (input: unknown, outcome: SpawnLaunchOutcome) => Promise<void>) {
  const db = new Database(":memory:");
  databases.push(db);
  db.exec("CREATE TABLE sessions (id TEXT PRIMARY KEY, status TEXT, metadata TEXT)");
  confluxIntegrationMigration.up(db);
  gen5MergeReturnMigration.up(db);
  return new ConfluxRequests(new ConfluxRepository(testDbPort(db)), {
    canSpawn: async () => null, launch, canBuild: () => false, spawnWaitMs: 0, onLaunched,
  });
}

describe("Conflux spawn → Cc change log (CC-CF-INV-05)", () => {
  it("builds an event the management intake accepts, keyed by the request", () => {
    const event = confluxSpawnEvent(spawn, "started");
    expect(event).toMatchObject({ kind: "conflux-spawn-started", project_code: "Cc", target_key: "feature/fast/debug/first", origin: "system" });
    expect(requireKind(event.kind)).toBe(event.kind);
    expect(requireKey(event.event_key, "event_key")).toBe(event.event_key);
    expect(requireProject(event.project_code)).toBe("Cc");
    expect(optionalKey(event.target_key, "target_key")).toBe(event.target_key);
    expect(requireText(event.summary, "summary", SUMMARY_LIMIT)).toContain("Example");
    expect(confluxSpawnEvent(spawn, "started").event_key).toBe(event.event_key);
    expect(confluxSpawnEvent(spawn, "failed").event_key).not.toBe(event.event_key);
    expect(confluxSpawnEvent({ ...spawn, idempotency_key: "request:2" }, "started").event_key).not.toBe(event.event_key);
    expect(confluxSpawnEvent({ ...spawn, title: "x".repeat(5_000) }, "uncertain").summary.length).toBeLessThan(SUMMARY_LIMIT);
  });

  it.each([
    ["started", async (): Promise<boolean> => true],
    ["failed", async (): Promise<boolean> => false],
    ["uncertain", async (): Promise<boolean> => { throw new Error("outcome unknown"); }],
  ] as const)("reports %s once per launch", async (outcome, launch) => {
    const onLaunched = vi.fn().mockResolvedValue(undefined);
    const service = requests(launch, onLaunched);
    await service.spawn(spawn);
    await service.spawn(spawn);
    expect(onLaunched).toHaveBeenCalledTimes(1);
    expect(onLaunched).toHaveBeenCalledWith(spawn, outcome);
  });

  it("keeps the spawn result when recording fails", async () => {
    const service = requests(async () => false, async () => { throw new Error("ledger down"); });
    expect(await service.spawn(spawn)).toEqual({ status: 409, error: "spawn_failed" });
  });
});
