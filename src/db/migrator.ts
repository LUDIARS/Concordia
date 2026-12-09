import type Database from "better-sqlite3";

import { LEDGER_STATEMENTS, LEDGER_SQL, migrationChecksum, orderMigrations, verifyAppliedMigration, type LedgerRow } from "./migration-plan.js";

export { migrationChecksum };

/** SQLite の台帳 (1〜) の migration。 凍結した台帳なので SQLite に固有の `up(db)` のまま持つ (spec/design/db-port.md §7)。 */
export interface NumberedMigration {
  version: number;
  name: string;
  source: string;
  up(db: Database.Database): void;
}

/**
 * The only schema writer. BEGIN IMMEDIATE serializes competing processes,
 * while the ledger checksum prevents an applied migration from being edited.
 * Every applied row is verified before anything new is applied; then each
 * pending migration applies with its ledger row in its own short transaction
 * (spec/design/db-port.md §7), re-reading the ledger inside the transaction so
 * a competing process that got there first is skipped.
 *
 * 同期の版 (移行の間の橋渡し)。 本番の起動は口の版 (port-migrator.ts の runSqliteMigrationsOnPort) を使い、
 * これはテストの `applyMigrations(db)` が使う。 手順は口の版と同じ (migration-plan.ts を共有する)。
 */
export function runMigrations(
  db: Database.Database,
  migrations: readonly NumberedMigration[],
  targetVersion: number,
): void {
  const ordered = orderMigrations(migrations);
  const checksums = new Map(ordered.map((migration) => [migration.version, migrationChecksum(migration)]));

  if (ledgerExists(db)) {
    const appliedRows = db.prepare(LEDGER_SQL.selectApplied).all() as LedgerRow[];
    const applied = new Map(appliedRows.map((row) => [row.version, row]));
    for (const migration of ordered) {
      const prior = applied.get(migration.version);
      if (prior) verifyAppliedMigration(migration, checksums.get(migration.version)!, prior);
    }
  }

  for (const migration of ordered) {
    const checksum = checksums.get(migration.version)!;
    db.transaction(() => {
      for (const statement of LEDGER_STATEMENTS) db.exec(statement);
      const prior = db.prepare(LEDGER_SQL.selectOne).get(migration.version) as LedgerRow | undefined;
      if (prior) {
        verifyAppliedMigration(migration, checksum, prior);
        return;
      }
      migration.up(db);
      db.prepare(LEDGER_SQL.insert).run(migration.version, migration.name, checksum, Date.now());
    }).immediate();
  }

  db.transaction(() => {
    for (const statement of LEDGER_STATEMENTS) db.exec(statement);
    db.prepare(LEDGER_SQL.upsertVersion).run(String(targetVersion));
  }).immediate();
}

function ledgerExists(db: Database.Database): boolean {
  return db.prepare(LEDGER_SQL.ledgerExists).get() !== undefined;
}
