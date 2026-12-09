import Database from "better-sqlite3";
import { afterEach, describe, expect, it } from "vitest";
import { RuleServiceEventsRepo, type ServiceEventInput } from "./rule-service-events-repo.js";
import { applyMigrations } from "./schema.js";
import { testDbPort } from "../../tests/helpers/db.js";

const open: Database.Database[] = [];
afterEach(() => { for (const db of open.splice(0)) db.close(); });

const ev: ServiceEventInput = {
  source_event_id: "mm:release:42", service_code: "Mm", feature_key: "notes", event_kind: "release",
  title: "Memoria 1.2", summary: "notes search", url: null, scope_key: "hq", occurred_at: 100,
};

describe("RuleServiceEventsRepo", () => {
  it("receives an event once by source_event_id and consumes it once", async () => {
    const db = new Database(":memory:");
    open.push(db);
    applyMigrations(db);
    const repo = new RuleServiceEventsRepo(testDbPort(db));
    const row = (await repo.receive(ev, 200))!;
    expect(await repo.receive(ev, 201)).toBeNull();
    expect((await repo.pending()).map((e) => e.id)).toEqual([row.id]);
    expect(await repo.consume(row.id, "rule-a")).toBe(true);
    expect(await repo.consume(row.id, "rule-b")).toBe(false);
    expect(await repo.pending()).toHaveLength(0);
  });

  it("ignores old pending events", async () => {
    const db = new Database(":memory:");
    open.push(db);
    applyMigrations(db);
    const repo = new RuleServiceEventsRepo(testDbPort(db));
    await repo.receive(ev, 200);
    expect(await repo.ignoreOlderThan(300)).toBe(1);
    expect(await repo.pending()).toHaveLength(0);
  });
});
