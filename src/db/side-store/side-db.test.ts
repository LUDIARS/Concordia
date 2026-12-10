import { existsSync } from "node:fs";
import { mkdtemp, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { afterEach, beforeEach, describe, expect, it } from "vitest";

import { openSideDb, truncateSideDbWal } from "./side-db.js";
import { SIDE_STORES, sideStoreDefinition } from "./side-stores.js";
import { sqlMigration } from "./sql-migration.js";

let root: string;
beforeEach(async () => { root = await mkdtemp(join(tmpdir(), "cc-side-db-")); });
afterEach(async () => { await rm(root, { recursive: true, force: true }); });

const v1 = sqlMigration({ version: 1, name: "baseline", statements: ["CREATE TABLE IF NOT EXISTS notes (id INTEGER PRIMARY KEY, body TEXT)"] });

describe("side store DB on the port", () => {
  it("applies ledgered migrations once, with secure_delete and WAL", async () => {
    const path = join(root, "nested", "store.sqlite");
    const db = await openSideDb("cloud_aws", [v1], { path, nowMs: () => 7 });
    expect(await db.query("PRAGMA secure_delete")).toEqual([{ secure_delete: 1 }]);
    expect(await db.query("PRAGMA journal_mode")).toEqual([{ journal_mode: "wal" }]);
    expect(await db.query("SELECT version, name FROM schema_migrations")).toEqual([{ version: 1, name: "baseline" }]);
    await db.exec("INSERT INTO notes (body) VALUES ('x')");
    await truncateSideDbWal(db);
    await db.close();
    await truncateSideDbWal(db);

    const again = await openSideDb("cloud_aws", [v1], { path });
    expect(await again.query("SELECT body FROM notes")).toEqual([{ body: "x" }]);
    await again.close();
  });

  it("refuses to open when an applied migration was edited", async () => {
    const path = join(root, "store.sqlite");
    await (await openSideDb("cloud_colab", [v1], { path })).close();
    const edited = sqlMigration({ version: 1, name: "baseline", statements: ["CREATE TABLE IF NOT EXISTS notes (id INTEGER PRIMARY KEY)"] });
    await expect(openSideDb("cloud_colab", [edited], { path })).rejects.toThrow();
  });

  it("does not create a file for onlyIfExists, and opens read-only without migrating", async () => {
    const path = join(root, "store.sqlite");
    expect(await openSideDb("glab_unity_hub", [v1], { path, onlyIfExists: true })).toBeNull();
    expect(existsSync(path)).toBe(false);
    await (await openSideDb("glab_unity_hub", [v1], { path })).close();
    const reader = await openSideDb("glab_unity_hub", [v1], { path, readOnly: true });
    expect(await reader.query("SELECT count(*) AS total FROM notes")).toEqual([{ total: 0 }]);
    await reader.close();
  });

  it("names a separate Postgres schema for every side store", () => {
    const schemas = SIDE_STORES.map((store) => store.postgresSchema);
    expect(new Set(schemas).size).toBe(SIDE_STORES.length);
    for (const schema of schemas) expect(schema).toMatch(/^cc_[a-z_]+$/);
    expect(sideStoreDefinition("cloud_observation").outsideWorkingDirectory).toBe(true);
  });
});
