import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { ConcordiaDbError } from "./db-error.js";
import type { DbPort } from "./types.js";
import { definePortContract } from "../../../tests/helpers/port-contract.js";
import { openTestPort, useEmptyPostgres } from "../../../tests/helpers/postgres.js";

// TEST_DATABASE_URL が無ければ beforeAll で落ちる (飛ばさない)。 SQLite 側は port-contract.test.ts。
describe("DbPort contract on Postgres", () => {
  const database = useEmptyPostgres();
  let port: DbPort;
  beforeAll(async () => {
    port = await openTestPort(database.url);
  });
  afterAll(async () => {
    await port?.close();
  });
  definePortContract(() => port);

  it("refuses writes inside a read transaction", async () => {
    await port.exec("CREATE TABLE IF NOT EXISTS read_only_probe (id TEXT PRIMARY KEY)");
    await expect(port.transaction((tx) => tx.exec("INSERT INTO read_only_probe (id) VALUES (?)", ["a"]), { mode: "read" }))
      .rejects.toBeInstanceOf(ConcordiaDbError);
    expect(await port.query("SELECT id FROM read_only_probe")).toEqual([]);
  });

  it("drops the bound values, DETAIL and HINT from a driver error", async () => {
    const marker = "value-that-must-not-leak";
    await port.exec("CREATE TABLE IF NOT EXISTS redaction_probe (id TEXT PRIMARY KEY)");
    await port.exec("INSERT INTO redaction_probe (id) VALUES (?)", [marker]);
    const error = await port.exec("INSERT INTO redaction_probe (id) VALUES (?)", [marker]).catch((caught: unknown) => caught);
    expect(error).toBeInstanceOf(ConcordiaDbError);
    const dbError = error as ConcordiaDbError;
    expect(dbError.code).toBe("23505");
    expect(dbError.table).toBe("redaction_probe");
    const everything = `${dbError.message}\n${dbError.stack ?? ""}\n${JSON.stringify(dbError)}\n${JSON.stringify(Object.entries(dbError))}`;
    expect(everything).not.toContain(marker);
    expect(everything).not.toMatch(/DETAIL|HINT|Key \(/);
  });

  it("expands an empty IN list without a syntax error", async () => {
    await port.exec("CREATE TABLE IF NOT EXISTS in_probe (id TEXT PRIMARY KEY)");
    expect(await port.query("SELECT id FROM in_probe WHERE id IN ()")).toEqual([]);
  });
});
