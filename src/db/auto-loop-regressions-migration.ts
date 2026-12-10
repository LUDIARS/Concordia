import type { NumberedMigration } from "./migrator.js";

/**
 * 自動ループの一時回帰の台帳の表 (spec/design/db-port.md §15.7)。
 *
 * repo の側 (`REGRESSION_SCHEMA`、 AutoLoopRepository の初回の利用) と同じ形を台帳に載せる。 既に初回の利用で作られた表は
 * `IF NOT EXISTS` でそのまま残す。 値には触れない。 ここに書いた SQL は凍結する。 表の形を変えるときは新しい版を足す。
 */
const STATEMENTS: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS auto_loop_regressions (
    id TEXT PRIMARY KEY, reference TEXT NOT NULL UNIQUE, sourceDay TEXT NOT NULL, project TEXT NOT NULL, repoPath TEXT NOT NULL,
    origin TEXT NOT NULL, merges TEXT NOT NULL,
    createdOn TEXT, expiresOn TEXT NOT NULL DEFAULT '', artifact TEXT, removedOn TEXT,
    creationPr TEXT, removalPr TEXT, lastDay TEXT, lastResult TEXT, issueDay TEXT, issueRef TEXT,
    runs INTEGER NOT NULL DEFAULT 0, maxRuns INTEGER NOT NULL DEFAULT 7
  )`,
  `CREATE TABLE IF NOT EXISTS auto_loop_regression_days (date TEXT PRIMARY KEY)`,
  `CREATE TABLE IF NOT EXISTS auto_loop_regression_jobs (
    key TEXT PRIMARY KEY, regressionId TEXT NOT NULL REFERENCES auto_loop_regressions(id),
    stage TEXT NOT NULL, runId TEXT NOT NULL UNIQUE, day TEXT NOT NULL,
    reservedAt INTEGER NOT NULL, released INTEGER NOT NULL DEFAULT 0, outcome TEXT
  )`,
  `CREATE UNIQUE INDEX IF NOT EXISTS auto_loop_regression_running
    ON auto_loop_regression_jobs(regressionId) WHERE outcome IS NULL`,
  `CREATE TABLE IF NOT EXISTS auto_loop_regression_reports (
    date TEXT NOT NULL, regressionId TEXT NOT NULL REFERENCES auto_loop_regressions(id),
    event TEXT NOT NULL, detail TEXT NOT NULL, PRIMARY KEY(date, regressionId, event)
  )`,
];

export const autoLoopRegressionsMigration: NumberedMigration = {
  version: 183,
  name: "auto-loop-regressions",
  source: "auto-loop temporary regression ledger (auto_loop_regressions / auto_loop_regression_days / auto_loop_regression_jobs / auto_loop_regression_reports) and the running-job index",
  up(db) {
    for (const statement of STATEMENTS) db.exec(statement);
  },
};
