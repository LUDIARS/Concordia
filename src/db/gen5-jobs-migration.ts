import type { NumberedMigration } from "./migrator.js";

/**
 * Gen5 の送り手の永続ジョブ (spec/feature/gen5-flow-driver.md CC-GEN5-DRIVE-03)。
 *
 * 改善提案の振り分けと中継・採用からの Actio タスク・マージ後の再試遊を、 再起動しても続きから回すための表。
 * キーは元の出来事から決まる (同じ出来事で 2 つ作らない)。 ここに書いた SQL は凍結する。 形を変えるときは新しい版を足す。
 */
const STATEMENTS: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS gen5_jobs (
    key TEXT PRIMARY KEY,
    kind TEXT NOT NULL CHECK (kind IN ('proposal', 'adoption', 'replay')),
    project_code TEXT NOT NULL,
    origin_key TEXT NOT NULL,
    state TEXT NOT NULL CHECK (state IN ('pending', 'running', 'done', 'failed')),
    attempts INTEGER NOT NULL DEFAULT 0,
    next_attempt_at INTEGER NOT NULL,
    payload TEXT,
    last_error TEXT,
    created_at INTEGER NOT NULL,
    updated_at INTEGER NOT NULL
  )`,
  `CREATE INDEX IF NOT EXISTS gen5_jobs_due ON gen5_jobs (state, kind, next_attempt_at)`,
];

export const gen5JobsMigration: NumberedMigration = {
  version: 185,
  name: "gen5-jobs",
  source: "Gen5 driver durable jobs (gen5_jobs) and its due index",
  up(db) {
    for (const statement of STATEMENTS) db.exec(statement);
  },
};
