/**
 * Postgres の台帳で migration を当てる (spec/design/db-port.md §15.3)。
 *
 * Postgres の台帳は SQLite の台帳 (版 1〜) と別に、 版 1 の baseline から数え直す。 当て方は口の版の
 * `migrateOnPort` (port-migrator.ts) と同じで、 その前後に Postgres だけの確かめを足す:
 *
 *   1. 台帳の表を bigint の列で作る (SQLite の台帳の DDL は INTEGER で、 Postgres では 32 bit になり ms の
 *      時刻が入らない)。 `migrateOnPort` の `CREATE TABLE IF NOT EXISTS` はその後は何もしない。
 *   2. 台帳に、 このコードが知らない版があれば止める (新しいコードが当てた DB を古いコードで開かない)。
 *   3. まだの migration を当てる (checksum の食い違いでも止まる)。
 *   4. スキーマの指紋を読み、 最新の版の指紋が台帳 (`schema_fingerprints`) に無ければ残す。 有れば比べ、
 *      違えば止める (台帳の外で変えたスキーマの上では動かない)。 コードに期待する指紋があれば、 それとも比べる。
 *
 * SRP: Postgres の台帳の決まりだけ。 1 つずつの当て方は port-migrator.ts。
 */

import { LEDGER_SQL, orderMigrations, type LedgerRow } from "../migration-plan.js";
import { migrateOnPort, type PortMigration } from "../port-migrator.js";
import { queryOne } from "../port/db-port.js";
import { hasTable } from "../port/schema-introspection.js";
import type { DbPort, DbTransaction, TransactionLimits } from "../port/types.js";
import { FINGERPRINT_TABLE, schemaFingerprint } from "./schema-fingerprint.js";

/** Postgres の台帳の表 (列の型を bigint にした版)。 */
export const POSTGRES_LEDGER_STATEMENTS: readonly string[] = Object.freeze([
  `CREATE TABLE IF NOT EXISTS schema_migrations (
      version    bigint PRIMARY KEY,
      name       text NOT NULL,
      checksum   text NOT NULL,
      applied_at bigint NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS schema_meta (
      key   text PRIMARY KEY,
      value text NOT NULL
    )`,
  `CREATE TABLE IF NOT EXISTS ${FINGERPRINT_TABLE} (
      version     bigint PRIMARY KEY,
      fingerprint text NOT NULL,
      recorded_at bigint NOT NULL
    )`,
]);

export class UnknownMigrationVersionError extends Error {
  constructor(readonly versions: readonly number[]) {
    super(`The database has migration versions this build does not know: ${versions.join(", ")}. Run a newer build.`);
    this.name = "UnknownMigrationVersionError";
  }
}

export class SchemaFingerprintMismatchError extends Error {
  constructor(readonly version: number, readonly expected: string, readonly actual: string) {
    super(`The Postgres schema at migration ${version} does not match its recorded fingerprint. It was changed outside the migrations.`);
    this.name = "SchemaFingerprintMismatchError";
  }
}

export interface PostgresMigrationOptions {
  /** コードが期待する最新の版の指紋。 測った値を置くまでは null (台帳に残した指紋とだけ比べる)。 */
  readonly expectedFingerprint?: string | null;
  readonly limits?: TransactionLimits;
  readonly nowMs?: () => number;
}

export interface PostgresMigrationResult {
  readonly applied: number[];
  readonly version: number;
  readonly fingerprint: string;
}

async function ensurePostgresLedger(tx: DbTransaction): Promise<void> {
  for (const statement of POSTGRES_LEDGER_STATEMENTS) await tx.exec(statement);
}

/** 台帳にあってコードに無い版。 */
export function unknownVersions(appliedVersions: readonly number[], known: readonly PortMigration[]): number[] {
  const knownVersions = new Set(known.map((migration) => migration.version));
  return appliedVersions.filter((version) => !knownVersions.has(version)).sort((a, b) => a - b);
}

async function rejectUnknownVersions(port: DbPort, ordered: readonly PortMigration[]): Promise<void> {
  if (!(await hasTable(port, "schema_migrations"))) return;
  const rows = await port.query<LedgerRow>(LEDGER_SQL.selectApplied);
  const unknown = unknownVersions(rows.map((row) => Number(row.version)), ordered);
  if (unknown.length > 0) throw new UnknownMigrationVersionError(unknown);
}

async function checkFingerprint(port: DbPort, version: number, expected: string | null, nowMs: () => number): Promise<string> {
  const actual = await schemaFingerprint(port);
  if (expected !== null && expected !== actual) throw new SchemaFingerprintMismatchError(version, expected, actual);
  const recorded = await port.transaction(async (tx) => {
    await tx.exec(`INSERT INTO ${FINGERPRINT_TABLE} (version, fingerprint, recorded_at) VALUES (?, ?, ?) ON CONFLICT (version) DO NOTHING`,
      [version, actual, nowMs()]);
    return queryOne<{ fingerprint: string }>(tx, `SELECT fingerprint FROM ${FINGERPRINT_TABLE} WHERE version = ?`, [version]);
  }, { mode: "write" });
  if (recorded && recorded.fingerprint !== actual) throw new SchemaFingerprintMismatchError(version, recorded.fingerprint, actual);
  return actual;
}

/** Postgres の口で migration を当て、 スキーマの指紋を確かめる。 */
export async function migratePostgres(
  port: DbPort,
  migrations: readonly PortMigration[],
  { expectedFingerprint = null, limits, nowMs = Date.now }: PostgresMigrationOptions = {},
): Promise<PostgresMigrationResult> {
  if (port.kind !== "postgres") throw new TypeError("migratePostgres runs on a Postgres port only.");
  const ordered = orderMigrations(migrations);
  await port.transaction(ensurePostgresLedger, { mode: "write" });
  await rejectUnknownVersions(port, ordered);
  const version = ordered.at(-1)?.version ?? 0;
  const applied = await migrateOnPort(port, ordered, version, { ...(limits ? { limits } : {}), nowMs });
  const fingerprint = await checkFingerprint(port, version, expectedFingerprint, nowMs);
  return { applied, version, fingerprint };
}
