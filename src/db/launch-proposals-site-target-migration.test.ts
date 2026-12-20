import Database from "better-sqlite3";
import { describe, expect, it } from "vitest";
import { runMigrations } from "./migrator.js";
import { MIGRATIONS, SCHEMA_VERSION } from "./schema.js";

describe("launch-proposals site-target migration (190)", () => {
  it("upgrades from 189 to 190 preserving existing rows, allowing site_pending, and adding site link columns & indexes", () => {
    const db = new Database(":memory:");
    try {
      runMigrations(db, MIGRATIONS.filter((m) => m.version <= 189), 189);

      // 既存行 (189 時点) を入れておく
      db.prepare(`
        INSERT INTO launch_proposals (
          id, kind, source_key, project, title, body,
          task_reference, preferred_target, origin_ref, issuer,
          state, selected_stages_json, selected_commander, selected_target,
          run_note, ticket_id, launched_session_id, launch_error, dismiss_reason,
          created_at, updated_at, expires_at
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
      `).run(
        "lp_existing",
        "owner-task",
        "existing:1",
        "Concordia",
        "既存提案",
        "本文",
        "actio:1",
        "hq-pc",
        null,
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

      // 189 時点では site_pending は CHECK 違反
      expect(() =>
        db.prepare(`UPDATE launch_proposals SET state = 'site_pending' WHERE id = 'lp_existing'`).run(),
      ).toThrow(/CHECK constraint failed/);

      // 190 へ複数回適用しても冪等
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);
      runMigrations(db, MIGRATIONS, SCHEMA_VERSION);

      const existing = db.prepare(
        "SELECT id, state, target_site_id, site_proposal_id, hq_proposal_id FROM launch_proposals WHERE id = 'lp_existing'",
      ).get();
      expect(existing).toEqual({
        id: "lp_existing",
        state: "pending",
        target_site_id: null,
        site_proposal_id: null,
        hq_proposal_id: null,
      });

      // site_pending と新列の保存が可能
      db.prepare(
        "UPDATE launch_proposals SET state = 'site_pending', target_site_id = 'site-a', site_proposal_id = 'lp_site_1' WHERE id = 'lp_existing'",
      ).run();
      expect(
        db.prepare("SELECT state, target_site_id, site_proposal_id FROM launch_proposals WHERE id = 'lp_existing'").get(),
      ).toEqual({
        state: "site_pending",
        target_site_id: "site-a",
        site_proposal_id: "lp_site_1",
      });

      // 不正状態は引き続き CHECK 制約で拒否
      expect(() =>
        db.prepare("UPDATE launch_proposals SET state = 'bogus' WHERE id = 'lp_existing'").run(),
      ).toThrow(/CHECK constraint failed/);

      // 新インデックスが作られている
      const indexes = db.prepare(
        `SELECT name FROM sqlite_master WHERE type='index'
         AND name IN (
           'idx_launch_proposals_state_created',
           'idx_launch_proposals_pending_expires',
           'idx_launch_proposals_target_site',
           'idx_launch_proposals_hq_proposal'
         ) ORDER BY name`,
      ).all();
      expect(indexes).toEqual([
        { name: "idx_launch_proposals_hq_proposal" },
        { name: "idx_launch_proposals_pending_expires" },
        { name: "idx_launch_proposals_state_created" },
        { name: "idx_launch_proposals_target_site" },
      ]);
    } finally {
      db.close();
    }
  });
});
