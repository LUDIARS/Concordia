import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { runMigrations } from "./migrator.js";
import { MIGRATIONS, SCHEMA_VERSION } from "./schema.js";

describe("launch-proposals migration (188)", () => {
  it("upgrades from 187 to 188 idempotently, enforces kind/state CHECK and UNIQUE(source_key), and creates indexes", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((m) => m.version <= 187), 187);
      expect(db.prepare("SELECT name FROM sqlite_master WHERE type='table' AND name='launch_proposals'").get()).toBeUndefined();

      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);

      expect(
        db
          .prepare(
            "SELECT name FROM sqlite_master WHERE type='index' AND name IN ('idx_launch_proposals_state_created', 'idx_launch_proposals_pending_expires') ORDER BY name",
          )
          .all(),
      ).toEqual([
        { name: "idx_launch_proposals_pending_expires" },
        { name: "idx_launch_proposals_state_created" },
      ]);

      const insert = db.prepare(`
        INSERT INTO launch_proposals (
          id, kind, source_key, project, title, body,
          task_reference, preferred_target, origin_ref, issuer,
          state, selected_stages_json, selected_commander, selected_target,
          run_note, ticket_id, launched_session_id, launch_error, dismiss_reason,
          created_at, updated_at, expires_at
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      `);

      insert.run(
        "lp_11111111",
        "owner-task",
        "owner-task:1",
        "Concordia",
        "実装カードを追加する",
        "本文",
        "actio:1",
        "hq-pc",
        "origin:1",
        "owner",
        "pending",
        null,
        null,
        null,
        null,
        null,
        null,
        null,
        null,
        1000,
        1000,
        2000,
      );

      // source_key 重複は拒否される
      expect(() =>
        insert.run(
          "lp_22222222",
          "kaizen-fix",
          "owner-task:1",
          "Concordia",
          "重複",
          "本文",
          null,
          null,
          null,
          null,
          "pending",
          null,
          null,
          null,
          null,
          null,
          null,
          null,
          null,
          1001,
          1001,
          2001,
        ),
      ).toThrow(/UNIQUE constraint failed/);

      // 不正な kind は CHECK 制約で拒否される
      expect(() =>
        insert.run(
          "lp_33333333",
          "unknown-kind",
          "unknown:1",
          null,
          "不正種類",
          "本文",
          null,
          null,
          null,
          null,
          "pending",
          null,
          null,
          null,
          null,
          null,
          null,
          null,
          null,
          1002,
          1002,
          2002,
        ),
      ).toThrow(/CHECK constraint failed/);

      // 不正な state は CHECK 制約で拒否される
      expect(() =>
        insert.run(
          "lp_44444444",
          "agent-request",
          "agent:1",
          null,
          "不正状態",
          "本文",
          null,
          null,
          null,
          "dots",
          "unknown-state",
          null,
          null,
          null,
          null,
          null,
          null,
          null,
          null,
          1003,
          1003,
          2003,
        ),
      ).toThrow(/CHECK constraint failed/);
    } finally {
      db.close();
    }
  });
});
