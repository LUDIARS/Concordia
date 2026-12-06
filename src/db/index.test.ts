import Database from "better-sqlite3";
import { mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { describe, expect, it } from "vitest";
import { applySecureDelete, closeDb, openDb } from "./index.js";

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
