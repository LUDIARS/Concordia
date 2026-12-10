import { describe, expect, it } from "vitest";

import { makeRawTestDb } from "../../../tests/helpers/db.js";
import { createSqliteDbPort } from "../port/sqlite-driver.js";
import type { PortMigration } from "../port-migrator.js";
import { CONCORDIA_POSTGRES_MIGRATIONS } from "./concordia-migrations.js";
import { migratePostgres, POSTGRES_LEDGER_STATEMENTS, unknownVersions } from "./postgres-migrator.js";
import { fingerprintOfShape, schemaFingerprint, schemaShapeLines } from "./schema-fingerprint.js";

const migration = (version: number): PortMigration => ({ version, name: `m${version}`, checksum: `c${version}`, up: () => undefined });

describe("Postgres migration ledger", () => {
  it("finds ledger versions the code does not know", () => {
    expect(unknownVersions([1, 2, 5, 3], [migration(1), migration(2), migration(3)])).toEqual([5]);
    expect(unknownVersions([], [migration(1)])).toEqual([]);
  });

  it("creates the ledger with bigint columns", () => {
    expect(POSTGRES_LEDGER_STATEMENTS.join("\n")).toMatch(/applied_at bigint NOT NULL/);
    expect(POSTGRES_LEDGER_STATEMENTS.join("\n")).toMatch(/schema_fingerprints/);
  });

  it("keeps the Postgres ledger versions positive and unique", () => {
    const versions = CONCORDIA_POSTGRES_MIGRATIONS.map((entry) => entry.version);
    expect(new Set(versions).size).toBe(versions.length);
    for (const version of versions) expect(version).toBeGreaterThan(0);
  });

  it("runs on Postgres ports only", async () => {
    const port = createSqliteDbPort(makeRawTestDb());
    await expect(migratePostgres(port, [])).rejects.toThrow(/Postgres port only/);
    await expect(schemaFingerprint(port)).rejects.toThrow(/Postgres catalog only/);
  });
});

describe("schema fingerprint", () => {
  it("leaves the fingerprint table out and is stable for the same shape", () => {
    const rows = [
      { kind: "table", name: "teams", detail: "r" },
      { kind: "column", name: "teams.id", detail: "text not_null=true" },
      { kind: "table", name: "schema_fingerprints", detail: "r" },
      { kind: "column", name: "schema_fingerprints.version", detail: "bigint" },
      { kind: "index", name: "schema_fingerprints_pkey", detail: "CREATE UNIQUE INDEX ..." },
      { kind: "function", name: "f", detail: "line1\r\nline2" },
    ];
    const lines = schemaShapeLines(rows);
    expect(lines).toEqual(["table\tteams\tr", "column\tteams.id\ttext not_null=true", "function\tf\tline1\nline2"]);
    expect(fingerprintOfShape(lines)).toMatch(/^[0-9a-f]{64}$/);
    expect(fingerprintOfShape(lines)).toBe(fingerprintOfShape([...lines]));
    expect(fingerprintOfShape(lines)).not.toBe(fingerprintOfShape(lines.slice(1)));
  });
});
