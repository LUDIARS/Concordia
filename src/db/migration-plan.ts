/**
 * migration の台帳の決まり (順番の検査・checksum・台帳の SQL)。 同期の版 (migrator.ts) と口の版
 * (port-migrator.ts) が共有する (spec/design/db-port.md §7)。
 *
 * 台帳の SQL は SQLite と Postgres の両方でそのまま通る書き方にしてある (型は INTEGER / TEXT、
 * upsert は ON CONFLICT)。 表の有無の確かめ (`ledgerExists`) だけが SQLite の書き方で、 口の版は
 * schema-introspection.ts を使う。
 *
 * SRP: 台帳の決まりだけ。 トランザクションの張り方は各版。
 */

import { createHash } from "node:crypto";

/** 台帳に載せる migration の共通部分。 */
export interface MigrationIdentity {
  readonly version: number;
  readonly name: string;
}

export interface LedgerRow {
  version: number;
  name: string;
  checksum: string;
}

export function migrationChecksum(migration: { version: number; name: string; source: string }): string {
  return createHash("sha256")
    .update(`${migration.version}\n${migration.name}\n${migration.source}`, "utf8")
    .digest("hex");
}

/** 版の番号が正の整数で重ならないことを確かめ、 番号の順に並べる。 */
export function orderMigrations<M extends MigrationIdentity>(migrations: readonly M[]): M[] {
  const ordered = [...migrations].sort((a, b) => a.version - b.version);
  const versions = new Set<number>();
  for (const migration of ordered) {
    if (!Number.isInteger(migration.version) || migration.version <= 0 || versions.has(migration.version)) {
      throw new Error(`invalid or duplicate migration version: ${migration.version}`);
    }
    versions.add(migration.version);
  }
  return ordered;
}

/** 当て済みの行と実装が食い違えば止める (編集された migration で起動させない)。 */
export function verifyAppliedMigration(migration: MigrationIdentity, checksum: string, prior: LedgerRow): void {
  if (prior.name !== migration.name || prior.checksum !== checksum) {
    throw new Error(`migration checksum mismatch at ${migration.version}:${migration.name}`);
  }
}

/** 台帳の表。 どの migration のトランザクションでも最初に (無ければ) 作る。 */
export const LEDGER_STATEMENTS: readonly string[] = Object.freeze([
  `CREATE TABLE IF NOT EXISTS schema_migrations (
      version    INTEGER PRIMARY KEY,
      name       TEXT NOT NULL,
      checksum   TEXT NOT NULL,
      applied_at INTEGER NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS schema_meta (
      key TEXT PRIMARY KEY,
      value TEXT NOT NULL
    )`,
]);

export const LEDGER_SQL = Object.freeze({
  ledgerExists: `SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'schema_migrations'`,
  selectApplied: `SELECT version, name, checksum FROM schema_migrations ORDER BY version`,
  selectOne: `SELECT version, name, checksum FROM schema_migrations WHERE version = ?`,
  insert: `INSERT INTO schema_migrations(version, name, checksum, applied_at) VALUES (?, ?, ?, ?)`,
  upsertVersion: `INSERT INTO schema_meta(key, value) VALUES('version', ?)
       ON CONFLICT(key) DO UPDATE SET value = excluded.value`,
});
