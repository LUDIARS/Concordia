import type { NumberedMigration } from "./migrator.js";

/**
 * Actio の人の確認チェックシートの表 (spec/design/db-port.md §15.7)。
 *
 * repo の側 (`CONFIRMATION_SCHEMA`、 TriageRepository の初回の利用) と同じ形を台帳に載せる。 既に初回の利用で作られた表は
 * `IF NOT EXISTS` でそのまま残す。 値には触れない。 ここに書いた SQL は凍結する。 表の形を変えるときは新しい版を足す。
 */
const STATEMENTS: readonly string[] = [
  `CREATE TABLE IF NOT EXISTS actio_checksheet_days (
    day TEXT PRIMARY KEY, discovery_failed INTEGER NOT NULL
  )`,
  `CREATE TABLE IF NOT EXISTS actio_checksheet_projects (
    id INTEGER PRIMARY KEY, day TEXT NOT NULL, name TEXT NOT NULL, binding_key TEXT NOT NULL, error TEXT
  )`,
  `CREATE INDEX IF NOT EXISTS actio_checksheet_projects_day ON actio_checksheet_projects (day)`,
  `CREATE TABLE IF NOT EXISTS actio_checksheet_items (
    project INTEGER NOT NULL, task_id TEXT NOT NULL, revision TEXT NOT NULL, title TEXT NOT NULL, prs TEXT NOT NULL,
    PRIMARY KEY (project, task_id)
  )`,
  `CREATE TABLE IF NOT EXISTS actio_checksheet_decisions (
    id TEXT PRIMARY KEY, task_id TEXT NOT NULL, revision TEXT NOT NULL, project INTEGER NOT NULL,
    action TEXT NOT NULL, note TEXT NOT NULL, actor TEXT NOT NULL, at INTEGER NOT NULL, outcome TEXT NOT NULL,
    UNIQUE (task_id, revision)
  )`,
  `CREATE INDEX IF NOT EXISTS actio_checksheet_queue ON actio_checksheet_decisions (outcome, at)`,
];

export const actioChecksheetMigration: NumberedMigration = {
  version: 184,
  name: "actio-checksheet",
  source: "Actio human confirmation checksheet (actio_checksheet_days / actio_checksheet_projects / actio_checksheet_items / actio_checksheet_decisions) and their indexes",
  up(db) {
    for (const statement of STATEMENTS) db.exec(statement);
  },
};
