import Database from "better-sqlite3";
import { afterEach, describe, expect, it } from "vitest";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";

import type { DbPort } from "../../db/port/types.js";
import { canonicalIso, openGlabUnityHubDb } from "./hub-db.js";
import { GlabUnityHubRetentionRepo } from "./retention-repo.js";

const DAY = 24 * 60 * 60 * 1000;
const T0 = Date.parse("2026-01-01T00:00:00.000Z");
const at = (days: number) => new Date(T0 + days * DAY).toISOString();
const ALICE = "111111111111111111";
const BOB = "333333333333333333";

const cleanups: Array<() => Promise<void>> = [];
afterEach(async () => { for (const cleanup of cleanups.splice(0).reverse()) await cleanup(); });

async function memory(): Promise<DbPort> {
  const db = await openGlabUnityHubDb(":memory:");
  cleanups.push(() => db.close());
  return db;
}

async function token(db: DbPort, id: string, user: string, input: { expiresAt: string; revokedAt?: string | null }) {
  await db.exec(`INSERT INTO glab_unity_tokens (id, token_hash, display_prefix, discord_user_id, guild_id, label, created_at, expires_at, revoked_at)
    VALUES (?, ?, ?, ?, 'g', 'pc', ?, ?, ?)`, [id, `hash-${id}`, `glab_${id}`, user, at(0), input.expiresAt, input.revokedAt ?? null]);
}

async function audit(db: DbPort, user: string, when: string) {
  await db.exec(`INSERT INTO glab_unity_audit (at, kind, token_id, discord_user_id, country, ip, operation, result, detail)
    VALUES (?, 'ws', 't', ?, 'JP', '203.0.113.*', 'hub.whoami', 'ok', 'x')`, [when, user]);
}

async function draft(db: DbPort, id: string, input: { status: string; updatedAt: string; reviewedBy?: string | null; comment?: string | null }) {
  await db.exec(`INSERT INTO glab_unity_spec_drafts (id, project, repo, pr_number, pr_url, head_sha, title, praeforma_project_id,
      status, body, reviewed_by, review_comment, created_at, updated_at)
    VALUES (?, 'CC', 'org/repo', 1, 'https://example.test/pr/1', ?, 't', 'pf', ?, 'draft body', ?, ?, ?, ?)`,
  [id, `sha-${id}`, input.status, input.reviewedBy ?? null, input.comment ?? null, input.updatedAt, input.updatedAt]);
}

describe("GLab-UnityHub retention", () => {
  it("clears decided draft bodies, comments and reviewers and deletes rows at their own periods", async () => {
    const db = await memory();
    await draft(db, "decided", { status: "rejected", updatedAt: at(0), reviewedBy: ALICE, comment: "違う" });
    await draft(db, "open", { status: "draft", updatedAt: at(0) });
    const repo = new GlabUnityHubRetentionRepo(db);
    const now = T0 + 400 * DAY;
    expect(await repo.clearReviewComments(T0, 10)).toBe(0);
    expect(await repo.clearReviewComments(now - 30 * DAY, 10)).toBe(1);
    expect(await repo.clearDecidedDraftBodies(now - 90 * DAY, 10)).toBe(1);
    expect(await repo.clearReviewers(now - 180 * DAY, 10)).toBe(1);
    expect(await db.query("SELECT id, body, reviewed_by, review_comment FROM glab_unity_spec_drafts ORDER BY id")).toEqual([
      { id: "decided", body: "", reviewed_by: null, review_comment: null },
      { id: "open", body: "draft body", reviewed_by: null, review_comment: null },
    ]);
    expect(await repo.deleteDrafts(now - 365 * DAY, 10)).toBe(2);
  });

  it("deletes tokens only after expiry or revocation, and trims the audit network data before the row", async () => {
    const db = await memory();
    await token(db, "expired", ALICE, { expiresAt: at(10) });
    await token(db, "revoked", ALICE, { expiresAt: at(400), revokedAt: at(5) });
    await token(db, "live", ALICE, { expiresAt: at(400) });
    await audit(db, ALICE, at(0));
    await audit(db, ALICE, at(100));
    const repo = new GlabUnityHubRetentionRepo(db);
    expect(await repo.deleteEndedTokens(T0 + 11 * DAY, 10)).toBe(2);
    expect((await db.query<{ id: string }>("SELECT id FROM glab_unity_tokens")).map((row) => row.id)).toEqual(["live"]);
    expect(await repo.clearAuditNetwork(T0 + 50 * DAY, 10)).toBe(1);
    expect(await repo.deleteAudit(T0 + 50 * DAY, 10)).toBe(1);
    expect(await db.query("SELECT at, ip, country FROM glab_unity_audit")).toEqual([{ at: at(100), ip: "203.0.113.*", country: "JP" }]);
  });

  it("deletes finished jobs only", async () => {
    const db = await memory();
    await db.exec(`INSERT INTO glab_unity_spec_jobs (repo, pr_number, head_sha, pr_url, title, enqueued_at, done_at)
      VALUES ('r', 1, 'a', 'u', 't', ?, ?), ('r', 2, 'b', 'u', 't', ?, NULL)`, [at(0), at(1), at(0)]);
    expect(await new GlabUnityHubRetentionRepo(db).deleteFinishedJobs(T0 + 40 * DAY, 10)).toBe(1);
    expect(await db.query("SELECT pr_number FROM glab_unity_spec_jobs")).toEqual([{ pr_number: 2 }]);
  });

  it("exports and erases one person's tokens, audit and reviews", async () => {
    const db = await memory();
    await token(db, "a", ALICE, { expiresAt: at(400) });
    await token(db, "b", BOB, { expiresAt: at(400) });
    await audit(db, ALICE, at(1));
    await audit(db, BOB, at(1));
    await draft(db, "d", { status: "accepted", updatedAt: at(1), reviewedBy: ALICE, comment: "ok" });
    const repo = new GlabUnityHubRetentionRepo(db);
    const exported = await repo.exportPerson(ALICE);
    expect(exported.glab_unity_tokens).toHaveLength(1);
    expect(JSON.stringify(exported)).not.toContain("hash-a");
    expect(exported.glab_unity_audit).toHaveLength(1);
    expect(exported.glab_unity_spec_drafts).toMatchObject([{ id: "d", review_comment: "ok" }]);
    expect(await repo.erasePerson(ALICE)).toEqual({ glab_unity_tokens: 1, glab_unity_audit: 1, glab_unity_spec_drafts: 1 });
    expect(await repo.exportPerson(ALICE)).toEqual({ glab_unity_tokens: [], glab_unity_audit: [], glab_unity_spec_drafts: [] });
    expect(await db.query("SELECT discord_user_id, ip, country, detail FROM glab_unity_audit ORDER BY id")).toEqual([
      { discord_user_id: "redacted", ip: null, country: null, detail: null },
      { discord_user_id: BOB, ip: "203.0.113.*", country: "JP", detail: "x" },
    ]);
  });
});

describe("GLab-UnityHub DB on the port", () => {
  it("adopts a file made with user_version 1 and refuses an unknown newer layout", async () => {
    const dir = await mkdtemp(join(tmpdir(), "cc-glab-hub-db-"));
    cleanups.push(() => rm(dir, { recursive: true, force: true }));
    const legacyPath = join(dir, "legacy.sqlite");
    const legacy = new Database(legacyPath);
    legacy.exec("CREATE TABLE glab_unity_calliope (project TEXT PRIMARY KEY, payload TEXT NOT NULL, generated_at TEXT NOT NULL)");
    legacy.pragma("user_version = 1");
    legacy.close();
    const adopted = await openGlabUnityHubDb(legacyPath);
    cleanups.push(() => adopted.close());
    expect((await adopted.query<{ version: number }>("SELECT version FROM schema_migrations ORDER BY version")).map((row) => row.version)).toEqual([1, 2]);

    const newerPath = join(dir, "newer.sqlite");
    const newer = new Database(newerPath);
    newer.pragma("user_version = 2");
    newer.close();
    await expect(openGlabUnityHubDb(newerPath)).rejects.toThrow("glab_unity_hub_schema_unknown");
  });

  it("accepts only canonical ISO times so that string comparison stays correct", () => {
    expect(canonicalIso("2026-01-01T00:00:00.000Z")).toBe("2026-01-01T00:00:00.000Z");
    expect(() => canonicalIso("2026-01-01T09:00:00+09:00")).toThrow("glab_unity_hub_time_not_canonical");
    expect(() => canonicalIso("2026-01-01")).toThrow("glab_unity_hub_time_not_canonical");
  });

  it("does not create a file when only checking for an existing one", async () => {
    const dir = await mkdtemp(join(tmpdir(), "cc-glab-hub-db-"));
    cleanups.push(() => rm(dir, { recursive: true, force: true }));
    expect(await openGlabUnityHubDb(join(dir, "missing.sqlite"), { onlyIfExists: true })).toBeNull();
  });
});
