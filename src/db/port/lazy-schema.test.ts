import Database from "better-sqlite3";
import { afterEach, describe, expect, it } from "vitest";
import { testDbPort } from "../../../tests/helpers/db.js";
import { createsFirstUseTables, execStatements, lazySchema } from "./lazy-schema.js";
import { columnNames } from "./schema-introspection.js";

const databases: Database.Database[] = [];
afterEach(() => { for (const db of databases.splice(0)) db.close(); });
function port() { const db = new Database(":memory:"); databases.push(db); return testDbPort(db); }

describe("lazySchema", () => {
  it("runs the DDL once for concurrent first uses", async () => {
    const db = port();
    let runs = 0;
    const ready = lazySchema(db, async (q) => { runs += 1; await execStatements(q, ["CREATE TABLE lazy_once (id TEXT)", "CREATE INDEX lazy_once_id ON lazy_once(id)"]); });
    await Promise.all([ready(), ready(), ready()]);
    await ready();
    expect(runs).toBe(1);
    expect(await columnNames(db, "lazy_once")).toEqual(new Set(["id"]));
  });

  it("retries after a failed attempt instead of remembering the failure", async () => {
    const db = port();
    let runs = 0;
    const ready = lazySchema(db, async (q) => {
      runs += 1;
      if (runs === 1) throw new Error("first attempt fails");
      await q.exec("CREATE TABLE lazy_retry (id TEXT)");
    });
    await expect(ready()).rejects.toThrow("first attempt fails");
    await ready();
    expect(runs).toBe(2);
    expect(await columnNames(db, "lazy_retry")).toEqual(new Set(["id"]));
  });

  it("leaves the tables to the Postgres baseline and runs no DDL on a Postgres port", async () => {
    let ran = 0;
    const postgres = { kind: "postgres" as const, query: async () => [], exec: async () => ({ changes: 0 }) };
    expect(createsFirstUseTables(postgres)).toBe(false);
    await lazySchema(postgres, async () => { ran += 1; })();
    expect(ran).toBe(0);
    expect(createsFirstUseTables(port())).toBe(true);
  });

  it("refuses a table name that is not a plain identifier", async () => {
    await expect(columnNames(port(), "x); DROP TABLE y; --")).rejects.toThrow("invalid table name");
  });
});
