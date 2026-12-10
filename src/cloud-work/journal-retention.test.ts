import Database from "better-sqlite3";
import { afterEach, describe, expect, it } from "vitest";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";

import type { DbPort } from "../db/port/types.js";
import { openAwsJournalDb } from "./aws-journal-db.js";
import { AwsJournalRetentionRepo } from "./aws-journal-retention.js";
import { colabJournalPath, openColabJournalDb } from "./colab-journal-db.js";
import { ColabJournalRetentionRepo } from "./colab-journal-retention.js";

const cleanups: Array<() => Promise<void>> = [];
afterEach(async () => { for (const cleanup of cleanups.splice(0).reverse()) await cleanup(); });

async function tempDir(): Promise<string> {
  const dir = await mkdtemp(join(tmpdir(), "cc-cloud-journal-retention-"));
  cleanups.push(() => rm(dir, { recursive: true, force: true }));
  return dir;
}

function track(db: DbPort): DbPort {
  cleanups.push(() => db.close());
  return db;
}

const awsPayload = (id: string, userId: string, extra: Record<string, unknown> = {}) => JSON.stringify({
  attemptId: id, taskReference: `task-${id}`, targetId: `target-${id}`, sessionId: "session-1",
  owner: { userId, organizationId: "org-1" }, ...extra,
});

async function awsRun(db: DbPort, id: string, input: { userId: string; active: boolean; releasedAt: number | null; payload?: Record<string, unknown> }) {
  await db.exec(
    `INSERT INTO aws_runs (id, scope, target, fingerprint, created_at, active, payload, released_at) VALUES (?, 'scope', ?, ?, 1, ?, ?, ?)`,
    [id, `target-${id}`, `fp-${id}`, input.active ? 1 : 0, awsPayload(id, input.userId, input.payload), input.releasedAt]);
}

describe("AWS run ledger retention", () => {
  it("deletes only rows whose release was confirmed, and keeps unreleased or unconfirmed rows forever", async () => {
    const db = track(await openAwsJournalDb(join(await tempDir(), "aws", "runs.sqlite")));
    await awsRun(db, "done", { userId: "u1", active: false, releasedAt: 100, payload: { job: { release: "confirmed" }, inputs: { a: 1 } } });
    await awsRun(db, "refused", { userId: "u1", active: false, releasedAt: 100, payload: { refusal: "quota" } });
    await awsRun(db, "unconfirmed", { userId: "u1", active: false, releasedAt: 100, payload: { job: { release: "pending" } } });
    await awsRun(db, "running", { userId: "u1", active: true, releasedAt: null, payload: { job: { release: "pending" } } });
    const repo = new AwsJournalRetentionRepo(db);

    expect(await repo.clearInputsReleasedBefore(101, 10)).toBe(1);
    expect(await repo.clearInputsReleasedBefore(101, 10)).toBe(0);
    expect(await repo.deleteReleasedBefore(100, 10)).toBe(0);
    expect(await repo.deleteReleasedBefore(101, 10)).toBe(2);
    const left = (await db.query<{ id: string }>("SELECT id FROM aws_runs ORDER BY id")).map((row) => row.id);
    expect(left).toEqual(["running", "unconfirmed"]);
  });

  it("deletes proposals at their expiry", async () => {
    const db = track(await openAwsJournalDb(join(await tempDir(), "runs.sqlite")));
    await db.exec(`INSERT INTO aws_proposals (id, session, scope, expires_at, payload) VALUES ('old', 's', 'scope', 1000, '{}'), ('new', 's', 'scope', 2000, '{}')`);
    expect(await new AwsJournalRetentionRepo(db).deleteExpiredProposals(1500, 10)).toBe(1);
    expect((await db.query<{ id: string }>("SELECT id FROM aws_proposals")).map((row) => row.id)).toEqual(["new"]);
  });

  it("exports the requester's runs and erases the requester only from released rows", async () => {
    const db = track(await openAwsJournalDb(join(await tempDir(), "runs.sqlite")));
    await awsRun(db, "done", { userId: "u1", active: false, releasedAt: 100, payload: { job: { release: "not_allocated" } } });
    await awsRun(db, "running", { userId: "u1", active: true, releasedAt: null });
    await awsRun(db, "other", { userId: "u2", active: false, releasedAt: 100, payload: { refusal: "quota" } });
    const repo = new AwsJournalRetentionRepo(db);
    expect((await repo.exportOwner("u1")).map((run) => [run.attempt_id, run.active])).toEqual([["done", false], ["running", true]]);
    expect(await repo.eraseOwner("u1")).toEqual({ erased: 1, kept: 1 });
    expect((await repo.exportOwner("u1")).map((run) => run.attempt_id)).toEqual(["running"]);
    expect((await repo.exportOwner("u2")).map((run) => run.attempt_id)).toEqual(["other"]);
    expect(await repo.exportOwner("u1%")).toEqual([]);
  });

  it("adopts a ledger created before the migrations and backfills the release time", async () => {
    const path = join(await tempDir(), "runs.sqlite");
    const legacy = new Database(path);
    legacy.exec(`CREATE TABLE aws_runs (id TEXT PRIMARY KEY, scope TEXT NOT NULL, target TEXT NOT NULL, fingerprint TEXT NOT NULL UNIQUE,
      created_at INTEGER NOT NULL, active INTEGER NOT NULL, version INTEGER NOT NULL DEFAULT 0, payload TEXT NOT NULL)`);
    legacy.prepare("INSERT INTO aws_runs (id, scope, target, fingerprint, created_at, active, payload) VALUES (?, 's', 't', ?, 42, ?, '{}')")
      .run("old", "fp-old", 0);
    legacy.prepare("INSERT INTO aws_runs (id, scope, target, fingerprint, created_at, active, payload) VALUES (?, 's', 't2', ?, 43, ?, '{}')")
      .run("live", "fp-live", 1);
    legacy.close();
    const db = track(await openAwsJournalDb(path));
    expect(await db.query("SELECT id, released_at FROM aws_runs ORDER BY id")).toEqual([
      { id: "live", released_at: null }, { id: "old", released_at: 42 },
    ]);
    expect((await db.query<{ version: number }>("SELECT version FROM schema_migrations ORDER BY version")).map((row) => row.version)).toEqual([1, 2]);
  });

  it("does not create the ledger when only checking for an existing file", async () => {
    expect(await openAwsJournalDb(join(await tempDir(), "missing.sqlite"), { onlyIfExists: true })).toBeNull();
  });
});

async function colabRun(db: DbPort, id: string, input: { userId: string; active: boolean; releasedAt: number | null; released: boolean }) {
  await db.exec(
    `INSERT INTO runs (id, fingerprint, owner_scope, payload, active, lease_owner, lease_until, created_at, released_at)
      VALUES (?, ?, ?, ?, ?, '', 0, 1, ?)`,
    [id, `fp-${id}`, `org-1:${input.userId}`, JSON.stringify({
      attemptId: id, taskReference: `task-${id}`, targetId: `target-${id}`,
      binding: { ownerId: input.userId, organizationId: "org-1" }, resourceRelease: input.released ? "released" : "pending",
    }), input.active ? 1 : 0, input.releasedAt]);
}

describe("Colab run ledger retention", () => {
  it("deletes released rows after the period and never deletes active rows", async () => {
    const root = await tempDir();
    const db = track(await openColabJournalDb(root));
    expect(colabJournalPath(root)).toContain("colab-runs.sqlite");
    await colabRun(db, "done", { userId: "u1", active: false, releasedAt: 100, released: true });
    await colabRun(db, "stuck", { userId: "u1", active: false, releasedAt: 100, released: false });
    await colabRun(db, "running", { userId: "u1", active: true, releasedAt: null, released: false });
    const repo = new ColabJournalRetentionRepo(db);
    expect(await repo.deleteReleasedBefore(100, 10)).toBe(0);
    expect(await repo.deleteReleasedBefore(101, 10)).toBe(1);
    expect((await db.query<{ id: string }>("SELECT id FROM runs ORDER BY id")).map((row) => row.id)).toEqual(["running", "stuck"]);
  });

  it("erases the requester only from released rows", async () => {
    const db = track(await openColabJournalDb(await tempDir()));
    await colabRun(db, "done", { userId: "u1", active: false, releasedAt: 100, released: true });
    await colabRun(db, "running", { userId: "u1", active: true, releasedAt: null, released: false });
    const repo = new ColabJournalRetentionRepo(db);
    expect((await repo.exportOwner("u1")).map((run) => run.attempt_id)).toEqual(["done", "running"]);
    expect(await repo.eraseOwner("u1")).toEqual({ erased: 1, kept: 1 });
    expect((await repo.exportOwner("u1")).map((run) => run.attempt_id)).toEqual(["running"]);
    expect(await db.query("SELECT owner_scope FROM runs WHERE id = 'done'")).toEqual([{ owner_scope: "redacted:done" }]);
  });
});
