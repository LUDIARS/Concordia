import type { NumberedMigration } from "./migrator.js";

/**
 * Gen5 の永続ジョブに「実装」(implement) を足す (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-09、 D28)。
 *
 * gen5_jobs.kind の CHECK に 'implement' を足すため表を作り直す。 既存の行はそのまま移す。
 * ここに書いた SQL は凍結する。 形を変えるときは新しい版を足す。
 */
export const gen5JobsImplementMigration: NumberedMigration = {
  version: 186,
  name: "gen5-jobs-implement",
  source: "gen5_jobs.kind implement (Cc が Actio のタスクを実装させる、 D28) v1",
  up(db) {
    db.exec(`
      CREATE TABLE gen5_jobs_v186 (
        key TEXT PRIMARY KEY,
        kind TEXT NOT NULL CHECK (kind IN ('proposal', 'adoption', 'implement', 'replay')),
        project_code TEXT NOT NULL,
        origin_key TEXT NOT NULL,
        state TEXT NOT NULL CHECK (state IN ('pending', 'running', 'done', 'failed')),
        attempts INTEGER NOT NULL DEFAULT 0,
        next_attempt_at INTEGER NOT NULL,
        payload TEXT,
        last_error TEXT,
        created_at INTEGER NOT NULL,
        updated_at INTEGER NOT NULL
      );
      INSERT INTO gen5_jobs_v186 (key, kind, project_code, origin_key, state, attempts, next_attempt_at, payload, last_error, created_at, updated_at)
        SELECT key, kind, project_code, origin_key, state, attempts, next_attempt_at, payload, last_error, created_at, updated_at
        FROM gen5_jobs;
      DROP TABLE gen5_jobs;
      ALTER TABLE gen5_jobs_v186 RENAME TO gen5_jobs;
      CREATE INDEX gen5_jobs_due ON gen5_jobs (state, kind, next_attempt_at);
    `);
  },
};
