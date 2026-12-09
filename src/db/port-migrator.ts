/**
 * 口の上で migration を当てる (spec/design/db-port.md §7)。 本番の起動 (src/db/index.ts の openDbPort) が使う。
 *
 * 手順 (同期の版 migrator.ts と同じ):
 *   1. 当て済みの行をすべて checksum で確かめる。 食い違えば何も当てずに止める。
 *   2. まだの migration を 1 つずつ、 その台帳の行と一緒に短いトランザクションで当てる。 トランザクションの
 *      中で台帳を読み直し、 別のプロセスが先に当てていれば飛ばす (BEGIN IMMEDIATE で並ぶ)。
 *   3. schema_meta の版を進める。
 *
 * 長いトランザクションを作らない決まりの例外: 1 つの migration は既存の行を書き直すことがあり、 既定の
 * 上限 (10 秒) を超えうる。 migration はサービスを始める前に走り、 待たせる相手が居ないので、
 * `MIGRATION_TRANSACTION_LIMITS` だけを緩める。 それでも 1 つの migration ごとに区切る。
 *
 * SRP: 口の上での当て方だけ。 台帳の決まりは migration-plan.ts、 SQLite の凍結した migration は schema.ts。
 */

import type { NumberedMigration } from "./migrator.js";
import { LEDGER_SQL, LEDGER_STATEMENTS, migrationChecksum, orderMigrations, verifyAppliedMigration, type LedgerRow } from "./migration-plan.js";
import { queryOne } from "./port/db-port.js";
import { hasTable } from "./port/schema-introspection.js";
import { withSqliteNative } from "./port/sqlite-driver.js";
import type { DbPort, DbTransaction, TransactionLimits } from "./port/types.js";

/** migration のトランザクションの上限 (起動時だけの例外。 上の説明を参照)。 */
export const MIGRATION_TRANSACTION_LIMITS: TransactionLimits = Object.freeze({
  maxDurationMs: 300_000,
  maxIdleMs: 60_000,
});

/** 口の上の migration。 `up` は tx だけを使う (Postgres の台帳はこの形で書く)。 */
export interface PortMigration {
  readonly version: number;
  readonly name: string;
  readonly checksum: string;
  up(tx: DbTransaction): Promise<void> | void;
}

async function ensureLedger(tx: DbTransaction): Promise<void> {
  for (const statement of LEDGER_STATEMENTS) await tx.exec(statement);
}

async function verifyApplied(port: DbPort, ordered: readonly PortMigration[]): Promise<void> {
  if (!(await hasTable(port, "schema_migrations"))) return;
  const rows = await port.query<LedgerRow>(LEDGER_SQL.selectApplied);
  const applied = new Map(rows.map((row) => [Number(row.version), row]));
  for (const migration of ordered) {
    const prior = applied.get(migration.version);
    if (prior) verifyAppliedMigration(migration, migration.checksum, prior);
  }
}

/** 口の上で migration を当てる。 当てた版の番号を返す。 */
export async function migrateOnPort(
  port: DbPort,
  migrations: readonly PortMigration[],
  targetVersion: number,
  { limits = MIGRATION_TRANSACTION_LIMITS, nowMs = Date.now }: { limits?: TransactionLimits; nowMs?: () => number } = {},
): Promise<number[]> {
  const ordered = orderMigrations(migrations);
  await verifyApplied(port, ordered);

  const appliedNow: number[] = [];
  for (const migration of ordered) {
    const applied = await port.transaction(async (tx) => {
      await ensureLedger(tx);
      const prior = await queryOne<LedgerRow>(tx, LEDGER_SQL.selectOne, [migration.version]);
      if (prior) {
        verifyAppliedMigration(migration, migration.checksum, prior);
        return false;
      }
      await migration.up(tx);
      await tx.exec(LEDGER_SQL.insert, [migration.version, migration.name, migration.checksum, nowMs()]);
      return true;
    }, { mode: "write", limits });
    if (applied) appliedNow.push(migration.version);
  }

  await port.transaction(async (tx) => {
    await ensureLedger(tx);
    await tx.exec(LEDGER_SQL.upsertVersion, [String(targetVersion)]);
  }, { mode: "write" });
  return appliedNow;
}

/** SQLite の凍結した台帳の migration を、 口の上の migration にする (`up(db)` は生の接続で同期に走る)。 */
export function sqliteMigrationsOnPort(migrations: readonly NumberedMigration[]): PortMigration[] {
  return migrations.map((migration) => ({
    version: migration.version,
    name: migration.name,
    checksum: migrationChecksum(migration),
    up: (tx: DbTransaction) => {
      withSqliteNative(tx, (database) => migration.up(database));
    },
  }));
}

/** SQLite の台帳を口の上で当てる。 */
export function runSqliteMigrationsOnPort(
  port: DbPort,
  migrations: readonly NumberedMigration[],
  targetVersion: number,
  options?: { limits?: TransactionLimits; nowMs?: () => number },
): Promise<number[]> {
  return migrateOnPort(port, sqliteMigrationsOnPort(migrations), targetVersion, options);
}
