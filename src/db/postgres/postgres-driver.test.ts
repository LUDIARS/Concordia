import { describe, expect, it } from "vitest";

import { ConcordiaDbError } from "../port/db-error.js";
import type { PostgresPoolLease } from "./postgres-connection.js";
import { createPostgresDbPort, WRITE_LOCK_SQL } from "./postgres-driver.js";

interface Call {
  readonly on: "pool" | "reserved";
  readonly sql: string;
  readonly params: readonly unknown[];
}

/** postgres.js の Sql の代わり。 走らせた文を覚え、 決めた文で失敗する。 */
function fakePool(options: { failOn?: RegExp; rows?: Record<string, unknown>[] } = {}) {
  const calls: Call[] = [];
  let released = 0;
  let ended = 0;
  const run = (on: Call["on"]) => async (sql: string, params: readonly unknown[] = []) => {
    calls.push({ on, sql, params });
    if (options.failOn?.test(sql)) {
      throw Object.assign(new Error("boom with value person-value"), { code: "23505", table_name: "kv", detail: "Key (k)=(person-value)" });
    }
    return Object.assign([...(options.rows ?? [])], { count: options.rows?.length ?? 1 });
  };
  const sql = {
    unsafe: run("pool"),
    reserve: async () => ({ unsafe: run("reserved"), release: () => { released += 1; } }),
  };
  const lease = {
    sql: sql as unknown as PostgresPoolLease["sql"],
    release: async () => { ended += 1; },
  } satisfies PostgresPoolLease;
  return { lease, calls, released: () => released, ended: () => ended };
}

describe("Postgres driver", () => {
  it("translates placeholders and returns rows and counts", async () => {
    const pool = fakePool({ rows: [{ v: 1 }] });
    const port = createPostgresDbPort(pool.lease);
    expect(port.kind).toBe("postgres");
    expect(await port.query("SELECT v FROM kv WHERE k = ? AND x IN ()", ["a"])).toEqual([{ v: 1 }]);
    expect(await port.exec("DELETE FROM kv WHERE k = ?", ["a"])).toEqual({ changes: 1 });
    expect(pool.calls.map((call) => call.sql)).toEqual([
      "SELECT v FROM kv WHERE k = $1 AND x = ANY('{}')",
      "DELETE FROM kv WHERE k = $1",
    ]);
  });

  it("serializes write transactions with one advisory lock and commits", async () => {
    const pool = fakePool();
    const port = createPostgresDbPort(pool.lease);
    await port.transaction(async (tx) => {
      await tx.exec("UPDATE kv SET v = ? WHERE k = ?", [1, "a"]);
    }, { mode: "write" });
    expect(pool.calls.map((call) => call.sql)).toEqual([
      "BEGIN ISOLATION LEVEL READ COMMITTED",
      WRITE_LOCK_SQL,
      "UPDATE kv SET v = $1 WHERE k = $2",
      "COMMIT",
    ]);
    expect(pool.calls.every((call) => call.on === "reserved")).toBe(true);
    expect(pool.released()).toBe(1);
  });

  it("reads in one snapshot without the write lock", async () => {
    const pool = fakePool();
    const port = createPostgresDbPort(pool.lease);
    await port.transaction(async (tx) => tx.query("SELECT 1"), { mode: "read" });
    expect(pool.calls.map((call) => call.sql)).toEqual(["BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY", "SELECT 1", "COMMIT"]);
  });

  it("can leave writes to the caller's own locks", async () => {
    const pool = fakePool();
    const port = createPostgresDbPort(pool.lease, { serializeWrites: false });
    await port.transaction(async () => undefined, { mode: "write" });
    expect(pool.calls.map((call) => call.sql)).toEqual(["BEGIN ISOLATION LEVEL READ COMMITTED", "COMMIT"]);
  });

  it("rolls back, releases the connection once and redacts driver errors", async () => {
    const pool = fakePool({ failOn: /^INSERT/ });
    const port = createPostgresDbPort(pool.lease);
    const failure = await port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (k) VALUES (?)", ["person-value"]);
    }, { mode: "write" }).catch((error: unknown) => error);
    expect(failure).toBeInstanceOf(ConcordiaDbError);
    expect(failure).toMatchObject({ code: "23505", table: "kv" });
    expect(JSON.stringify(failure) + String((failure as Error).message)).not.toContain("person-value");
    expect(pool.calls.at(-1)?.sql).toBe("ROLLBACK");
    expect(pool.released()).toBe(1);
  });

  it("returns the pool when the port closes", async () => {
    const pool = fakePool();
    const port = createPostgresDbPort(pool.lease);
    await port.close();
    await port.close();
    expect(pool.ended()).toBe(1);
  });
});
