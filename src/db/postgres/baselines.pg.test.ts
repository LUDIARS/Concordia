import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { PostgresTarget } from "../db-target.js";
import { SIDE_STORES, type SideStoreName } from "../side-store/side-stores.js";
import { queryOne } from "../port/db-port.js";
import type { DbPort } from "../port/types.js";
import { CONCORDIA_POSTGRES_FINGERPRINT, CONCORDIA_POSTGRES_MIGRATIONS } from "./concordia-migrations.js";
import { CONCORDIA_POSTGRES_BASELINE } from "./baselines/concordia.js";
import { openPostgresPort } from "./open-postgres.js";
import { migratePostgres } from "./postgres-migrator.js";
import { SIDE_STORE_POSTGRES_MIGRATIONS } from "./side-store-migrations.js";
import { CLOUD_AWS_POSTGRES_BASELINE } from "./baselines/cloud-aws.js";
import { CLOUD_COLAB_POSTGRES_BASELINE } from "./baselines/cloud-colab.js";
import { CLOUD_OBSERVATION_POSTGRES_BASELINE } from "./baselines/cloud-observation.js";
import { GLAB_UNITY_HUB_POSTGRES_BASELINE } from "./baselines/glab-unity-hub.js";
import { useConcordiaPostgres, useEmptyPostgres } from "../../../tests/helpers/postgres.js";

/** baseline の CREATE TABLE が作る表の名前。 */
function createdTables(statements: readonly string[]): string[] {
  const names = new Set<string>();
  for (const statement of statements) {
    const match = /^CREATE TABLE (?:IF NOT EXISTS )?"?([a-z_][a-z0-9_]*)"?/i.exec(statement.trim());
    if (match) names.add(match[1]!);
  }
  return [...names].sort();
}

const SIDE_STORE_BASELINES: Readonly<Record<SideStoreName, readonly string[]>> = {
  cloud_observation: CLOUD_OBSERVATION_POSTGRES_BASELINE,
  cloud_aws: CLOUD_AWS_POSTGRES_BASELINE,
  cloud_colab: CLOUD_COLAB_POSTGRES_BASELINE,
  glab_unity_hub: GLAB_UNITY_HUB_POSTGRES_BASELINE,
};

async function tablesIn(port: DbPort, schema: string): Promise<string[]> {
  const rows = await port.query<{ name: string }>(
    "SELECT table_name AS name FROM information_schema.tables WHERE table_schema = ? AND table_type = 'BASE TABLE' ORDER BY table_name",
    [schema],
  );
  return rows.map((row) => row.name);
}

// spec/design/db-port.md §15.7・§15.8。 生成した baseline を実際の Postgres に当てる。
// TEST_DATABASE_URL が無ければ beforeAll で落ちる (飛ばさない)。
describe("Concordia Postgres baseline", () => {
  const database = useConcordiaPostgres();
  let port: DbPort;
  beforeAll(async () => {
    port = await openPostgresPort(new PostgresTarget(database.url));
  });
  afterAll(async () => {
    await port?.close();
  });

  it("creates every table of the baseline", async () => {
    const present = new Set(await tablesIn(port, "public"));
    const missing = createdTables(CONCORDIA_POSTGRES_BASELINE).filter((name) => !present.has(name));
    expect(missing).toEqual([]);
  });

  it("records version 1 and applies nothing when opened again", async () => {
    const result = await migratePostgres(port, CONCORDIA_POSTGRES_MIGRATIONS, { expectedFingerprint: CONCORDIA_POSTGRES_FINGERPRINT });
    expect(result.applied).toEqual([]);
    expect(result.version).toBe(1);
    const ledger = await port.query("SELECT version, name FROM schema_migrations ORDER BY version");
    expect(ledger).toEqual([{ version: 1, name: "concordia-baseline" }]);
    // 測った指紋を concordia-migrations.ts の CONCORDIA_POSTGRES_FINGERPRINT に置く (置くまでは null)。
    console.info(`concordia postgres fingerprint: ${result.fingerprint}`);
    if (CONCORDIA_POSTGRES_FINGERPRINT !== null) expect(result.fingerprint).toBe(CONCORDIA_POSTGRES_FINGERPRINT);
  });

  it("hands out identity values after the seeded rows", async () => {
    const rows = await port.query<{ table_name: string; column_name: string }>(
      `SELECT table_name, column_name FROM information_schema.columns
       WHERE table_schema = 'public' AND is_identity = 'YES' ORDER BY table_name, column_name`,
    );
    expect(rows.length).toBeGreaterThan(0);
    for (const { table_name: table, column_name: column } of rows) {
      const max = await queryOne<{ value: number | null }>(port, `SELECT MAX("${column}") AS value FROM "${table}"`);
      if (max?.value === null || max?.value === undefined) continue;
      const sequence = await queryOne<{ name: string }>(port, "SELECT pg_get_serial_sequence(?, ?) AS name", [`public."${table}"`, column]);
      // 名前は pg_get_serial_sequence が引用符付きで返す。
      const state = await queryOne<{ last_value: number; is_called: number }>(port, `SELECT last_value, is_called FROM ${sequence!.name}`);
      const nextValue = state!.is_called ? Number(state!.last_value) + 1 : Number(state!.last_value);
      expect(nextValue, `${table}.${column}`).toBeGreaterThan(Number(max.value));
    }
  });
});

describe("side store Postgres baselines", () => {
  const database = useEmptyPostgres();

  for (const definition of SIDE_STORES) {
    it(`creates the ${definition.postgresSchema} schema with its baseline and reopens it without changes`, async () => {
      const target = new PostgresTarget(database.url);
      const migrations = SIDE_STORE_POSTGRES_MIGRATIONS[definition.name];
      expect(await openPostgresPort(target, { schema: definition.postgresSchema, readOnly: true, onlyIfSchemaExists: true })).toBeNull();
      const first = await openPostgresPort(target, { schema: definition.postgresSchema, migrations });
      try {
        const present = new Set(await tablesIn(first, definition.postgresSchema));
        const missing = createdTables(SIDE_STORE_BASELINES[definition.name]).filter((name) => !present.has(name));
        expect(missing).toEqual([]);
        expect(present.has("schema_migrations")).toBe(true);
        const again = await migratePostgres(first, migrations);
        expect(again.applied).toEqual([]);
        expect(again.version).toBe(1);
        // 本体のスキーマ (public) には置かない。
        expect(await tablesIn(first, "public")).not.toContain("schema_migrations");
      } finally {
        await first.close();
      }
    });
  }
});
