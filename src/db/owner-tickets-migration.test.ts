import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { runMigrations } from "./migrator.js";
import { MIGRATIONS, SCHEMA_VERSION } from "./schema.js";

describe("owner-tickets migration (187)", () => {
  it("upgrades from 186 to 187 idempotently, allows extensible issued_via values without CHECK rebuild, and enforces UNIQUE(proposal_id, request_id)", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((m) => m.version <= 186), 186);
      expect(db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name='owner_tickets'").get()).toBeUndefined();

      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);

      const tableSql = db.prepare("SELECT sql FROM sqlite_master WHERE type='table' AND name='owner_tickets'").get() as { sql: string } | undefined;
      expect(tableSql?.sql).toBeDefined();
      expect(tableSql?.sql).not.toMatch(/CHECK\s*\(/i);

      expect(db.prepare("SELECT name FROM sqlite_master WHERE type='index' AND name IN ('idx_owner_tickets_issued_at', 'idx_owner_tickets_proposal') ORDER BY name").all())
        .toEqual([
          { name: "idx_owner_tickets_issued_at" },
          { name: "idx_owner_tickets_proposal" },
        ]);

      const insert = db.prepare(`
        INSERT INTO owner_tickets (
          id, issued_at, issued_via, evidence, issued_by,
          proposal_id, request_id, project, consumed_at, launched_session_id
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      `);
      insert.run("ot_11111111", 1000, "web-instruction", "admin-token", "owner", "prop-1", "req-1", "Cc", 1000, null);
      // 同一 (proposal_id, request_id) は DB 制約で重複を拒否する。
      expect(() =>
        insert.run("ot_22222222", 1001, "web-instruction", "admin-token", "owner", "prop-1", "req-1", "Cc", 1001, null),
      ).toThrow(/UNIQUE constraint failed/);
      // 将来の入口種別 (remote-instruction 等) をテーブル再作成なしで格納できる。許可値検証はドメイン純関数が担う。
      expect(() =>
        insert.run("ot_33333333", 1002, "remote-instruction", "remote-caller", "owner", "prop-2", "req-2", "Cc", 1002, null),
      ).not.toThrow();
    } finally {
      db.close();
    }
  });
});
