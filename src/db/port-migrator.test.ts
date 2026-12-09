import { describe, expect, it } from "vitest";

import { makeRawTestDb, testDbPort } from "../../tests/helpers/db.js";
import { SCHEMA_FINGERPRINT, schemaFingerprint } from "./migration-ledger.js";
import { runMigrations, type NumberedMigration } from "./migrator.js";
import { migrateOnPort, runSqliteMigrationsOnPort, type PortMigration } from "./port-migrator.js";
import { TransactionLimitError } from "./port/errors.js";
import { createSqliteDbPort } from "./port/sqlite-driver.js";
import { MIGRATIONS, SCHEMA_VERSION, applyMigrationsOnPort, configureConnection } from "./schema.js";

const LEDGER = "SELECT version, name, checksum FROM schema_migrations ORDER BY version";

function migration(version: number, name: string, up: NumberedMigration["up"], source = name): NumberedMigration {
  return { version, name, source, up };
}

describe("migrations on the database port", () => {
  it("builds the same schema and ledger as the synchronous migrator", async () => {
    const viaPort = makeRawTestDb();
    configureConnection(viaPort);
    const port = createSqliteDbPort(viaPort);
    const applied = await applyMigrationsOnPort(port);
    expect(applied).toEqual(MIGRATIONS.map((entry) => entry.version).sort((a, b) => a - b));

    const viaSync = makeRawTestDb();
    runMigrations(viaSync, MIGRATIONS, SCHEMA_VERSION);

    expect(schemaFingerprint(viaPort)).toBe(SCHEMA_FINGERPRINT);
    expect(viaPort.prepare(LEDGER).all()).toEqual(viaSync.prepare(LEDGER).all());
    expect(viaPort.prepare("SELECT value FROM schema_meta WHERE key = 'version'").get()).toEqual({ value: String(SCHEMA_VERSION) });
    // 2 回目は何も当てない。
    expect(await applyMigrationsOnPort(port)).toEqual([]);
  });

  it("continues a database that the synchronous migrator left at an older version", async () => {
    const db = makeRawTestDb();
    runMigrations(db, MIGRATIONS.filter((entry) => entry.version <= 170), 170);
    const before = db.prepare(LEDGER).all();
    const applied = await runSqliteMigrationsOnPort(testDbPort(db), MIGRATIONS, SCHEMA_VERSION);
    expect(applied).toEqual(MIGRATIONS.filter((entry) => entry.version > 170).map((entry) => entry.version).sort((a, b) => a - b));
    expect(db.prepare(`${LEDGER.replace("ORDER BY", "WHERE version <= 170 ORDER BY")}`).all()).toEqual(before);
    expect(schemaFingerprint(db)).toBe(SCHEMA_FINGERPRINT);
  });

  it("refuses an edited migration before applying anything new", async () => {
    const db = makeRawTestDb();
    const port = testDbPort(db);
    await runSqliteMigrationsOnPort(port, [migration(2, "two", (database) => database.exec("CREATE TABLE two (id INTEGER)"))], 2);
    const pending = migration(1, "one", (database) => database.exec("CREATE TABLE one (id INTEGER)"));
    const edited = migration(2, "two", () => undefined, "edited source");
    await expect(runSqliteMigrationsOnPort(port, [pending, edited], 2)).rejects.toThrow(/checksum mismatch at 2:two/);
    expect(db.prepare("SELECT name FROM sqlite_master WHERE name = 'one'").get()).toBeUndefined();
  });

  it("rolls back only the failing migration with its ledger row and keeps the earlier ones", async () => {
    const db = makeRawTestDb();
    const port = testDbPort(db);
    const good = migration(1, "good", (database) => database.exec("CREATE TABLE good (id INTEGER)"));
    const broken = migration(2, "broken", (database) => {
      database.exec("CREATE TABLE partial_change (id INTEGER)");
      throw new Error("boom");
    });
    await expect(runSqliteMigrationsOnPort(port, [good, broken], 2)).rejects.toThrow("boom");
    expect(db.prepare("SELECT version FROM schema_migrations").all()).toEqual([{ version: 1 }]);
    expect(db.prepare("SELECT name FROM sqlite_master WHERE name = 'partial_change'").get()).toBeUndefined();
    expect(db.prepare("SELECT name FROM sqlite_master WHERE name = 'good'").get()).toEqual({ name: "good" });
    expect(db.prepare("SELECT value FROM schema_meta WHERE key = 'version'").get()).toBeUndefined();
  });

  it("leaves no ledger behind when the very first migration fails", async () => {
    const db = makeRawTestDb();
    const broken = migration(1, "broken", () => {
      throw new Error("boom");
    });
    await expect(runSqliteMigrationsOnPort(testDbPort(db), [broken], 1)).rejects.toThrow("boom");
    expect(db.prepare("SELECT name FROM sqlite_master WHERE name = 'schema_migrations'").get()).toBeUndefined();
  });

  it("skips a migration that another process applied after this one verified the ledger", async () => {
    const db = makeRawTestDb();
    const port = testDbPort(db);
    let ran = 0;
    const raced: PortMigration = {
      version: 1,
      name: "raced",
      checksum: "c1",
      up: async (tx) => {
        ran += 1;
        await tx.exec("CREATE TABLE raced (id INTEGER)");
      },
    };
    await migrateOnPort(port, [raced], 1);
    // 別のプロセスが当て終えた台帳 (同じ checksum) を前にしたら、 当て直さない。
    expect(await migrateOnPort(port, [raced], 1)).toEqual([]);
    expect(ran).toBe(1);
  });

  it("applies the migration limits to each migration transaction", async () => {
    let now = 0;
    const db = makeRawTestDb();
    const port = createSqliteDbPort(db, { clock: () => now });
    const slow: PortMigration = {
      version: 1,
      name: "slow",
      checksum: "s1",
      up: async (tx) => {
        await tx.exec("CREATE TABLE slow (id INTEGER)");
        now += 2_000;
      },
    };
    const error = await migrateOnPort(port, [slow], 1, { limits: { maxDurationMs: 1_000, maxIdleMs: 1_000 } })
      .catch((caught: unknown) => caught);
    expect(error).toBeInstanceOf(TransactionLimitError);
    expect(db.prepare("SELECT name FROM sqlite_master WHERE name = 'slow'").get()).toBeUndefined();
  });

  it("rejects duplicate versions before touching the database", async () => {
    const db = makeRawTestDb();
    const twice = [migration(1, "a", () => undefined), migration(1, "b", () => undefined)];
    await expect(runSqliteMigrationsOnPort(testDbPort(db), twice, 1)).rejects.toThrow(/duplicate migration version/);
    expect(db.prepare("SELECT name FROM sqlite_master WHERE name = 'schema_migrations'").get()).toBeUndefined();
  });
});
