import Database from "better-sqlite3";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { applySecureDelete, closeDb, currentDb, currentDbPort, openDb, openDbPort, WAL_JOURNAL_SIZE_LIMIT_BYTES } from "./index.js";
import { SCHEMA_FINGERPRINT, schemaFingerprint } from "./migration-ledger.js";
import { DbPortMisuseError } from "./port/errors.js";
import { legacySqliteDatabase } from "./port/sqlite-driver.js";
import { SCHEMA_VERSION } from "./schema.js";

describe("secure_delete", () => {
  it("applySecureDelete は消した中身をゼロ埋めする設定を有効にする", () => {
    const db = new Database(":memory:");
    expect(db.pragma("secure_delete", { simple: true })).toBe(0);
    applySecureDelete(db);
    expect(db.pragma("secure_delete", { simple: true })).toBe(1);
    db.close();
  });

  it("openDb で開いた接続は secure_delete が有効", () => {
    const dir = mkdtempSync(join(tmpdir(), "cc-securedel-"));
    try {
      const db = openDb(join(dir, "test.db"));
      expect(db.pragma("secure_delete", { simple: true })).toBe(1);
    } finally {
      closeDb();
      rmSync(dir, { recursive: true, force: true });
    }
  });
});

describe("openDbPort", () => {
  it("opens the database through the port, migrates it and shares the connection with the legacy bridge", async () => {
    const dir = mkdtempSync(join(tmpdir(), "cc-dbport-"));
    try {
      const port = await openDbPort(join(dir, "test.db"));
      expect(await openDbPort(join(dir, "test.db"))).toBe(port);
      expect(currentDbPort()).toBe(port);
      const db = currentDb();
      expect(legacySqliteDatabase(port)).toBe(db);
      expect(openDb(join(dir, "test.db"))).toBe(db);
      expect(db.pragma("secure_delete", { simple: true })).toBe(1);
      expect(db.pragma("journal_mode", { simple: true })).toBe("wal");
      expect(db.pragma("journal_size_limit", { simple: true })).toBe(WAL_JOURNAL_SIZE_LIMIT_BYTES);
      expect(await port.query("SELECT value FROM schema_meta WHERE key = 'version'")).toEqual([{ value: String(SCHEMA_VERSION) }]);
      expect(schemaFingerprint(db)).toBe(SCHEMA_FINGERPRINT);
    } finally {
      closeDb();
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it("closes the port together with the connection", async () => {
    const dir = mkdtempSync(join(tmpdir(), "cc-dbport-close-"));
    try {
      const port = await openDbPort(join(dir, "test.db"));
      closeDb();
      expect(port.closed).toBe(true);
      await expect(port.query("SELECT 1")).rejects.toThrow(DbPortMisuseError);
      expect(() => currentDbPort()).toThrow(/not open/);
      expect(() => currentDb()).toThrow(/not open/);
    } finally {
      closeDb();
      rmSync(dir, { recursive: true, force: true });
    }
  });
});
