import { createHash, randomBytes } from "node:crypto";
import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { runMigrations } from "./migrator.js";
import { MIGRATIONS, SCHEMA_VERSION } from "./schema.js";

describe("owner-widget-entry migration (189)", () => {
  it("upgrades from 188 to 189 idempotently, creates owner_device_keys / owner_entry_receipts and indexes", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((m) => m.version <= 188), 188);
      expect(db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name='owner_device_keys'").get()).toBeUndefined();
      expect(db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name='owner_entry_receipts'").get()).toBeUndefined();

      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);

      expect(
        db
          .prepare(
            "SELECT name FROM sqlite_master WHERE type='index' AND name IN ('idx_owner_device_keys_active', 'idx_owner_entry_receipts_created') ORDER BY name",
          )
          .all(),
      ).toEqual([
        { name: "idx_owner_device_keys_active" },
        { name: "idx_owner_entry_receipts_created" },
      ]);

      const hash1 = createHash("sha256").update(randomBytes(32)).digest("hex");
      const insertKey = db.prepare(`
        INSERT INTO owner_device_keys (id, name, key_hash, issued_at, revoked_at, last_used_at)
        VALUES (?, ?, ?, ?, ?, ?)
      `);
      insertKey.run("odk_1", "iPhone", hash1, 1000, null, null);
      // key_hash は UNIQUE
      expect(() => insertKey.run("odk_2", "iPhone-dup", hash1, 1001, null, null)).toThrow(/UNIQUE constraint failed/);

      const insertReceipt = db.prepare(`
        INSERT INTO owner_entry_receipts (endpoint, request_id, status_code, response_json, created_at)
        VALUES (?, ?, ?, ?, ?)
      `);
      insertReceipt.run("tasks", "req-1", 201, '{"ok":true}', 1000);
      // (endpoint, request_id) は複合主キー
      expect(() => insertReceipt.run("tasks", "req-1", 201, '{"ok":true}', 1001)).toThrow(/UNIQUE constraint failed/);
      // 別 endpoint なら同一 request_id を保存可能
      expect(() => insertReceipt.run("instructions", "req-1", 200, '{"ok":true}', 1002)).not.toThrow();
    } finally {
      db.close();
    }
  });
});
