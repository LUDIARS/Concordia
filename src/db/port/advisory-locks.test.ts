import { describe, expect, it } from "vitest";

import { makeRawTestDb } from "../../../tests/helpers/db.js";
import { lockKeysInOrder, orderedLockKeys } from "./advisory-locks.js";
import { createSqliteDbPort } from "./sqlite-driver.js";
import type { DbParams, DbTransaction } from "./types.js";

/** Postgres のトランザクションの代わり (走らせた文を覚える)。 */
function recordingTx(mode: DbTransaction["mode"]): DbTransaction & { calls: Array<{ sql: string; params: DbParams }> } {
  const calls: Array<{ sql: string; params: DbParams }> = [];
  return {
    kind: "postgres",
    mode,
    calls,
    async query<T>(sql: string, params: DbParams = []) {
      calls.push({ sql, params });
      return [] as T[];
    },
    async exec(sql: string, params: DbParams = []) {
      calls.push({ sql, params });
      return { changes: 0 };
    },
  };
}

describe("advisory locks", () => {
  it("orders keys ascending and drops duplicates", () => {
    expect(orderedLockKeys(["person:b", "company:x", "org:claude", "company:x"])).toEqual(["company:x", "org:claude", "person:b"]);
    expect(() => orderedLockKeys([""])).toThrow(TypeError);
  });

  it("takes transaction-scoped advisory locks in order on Postgres", async () => {
    const tx = recordingTx("write");
    await lockKeysInOrder(tx, ["self", "org:openai", "company:a"]);
    expect(tx.calls).toEqual([
      { sql: "SELECT pg_advisory_xact_lock(hashtextextended(?, 0)) AS locked", params: ["concordia:company:a"] },
      { sql: "SELECT pg_advisory_xact_lock(hashtextextended(?, 0)) AS locked", params: ["concordia:org:openai"] },
      { sql: "SELECT pg_advisory_xact_lock(hashtextextended(?, 0)) AS locked", params: ["concordia:self"] },
    ]);
  });

  it("refuses to lock inside a read transaction", async () => {
    await expect(lockKeysInOrder(recordingTx("read"), ["self"])).rejects.toThrow(/write transaction/);
  });

  it("does nothing on SQLite, where the write transaction already has one writer", async () => {
    const port = createSqliteDbPort(makeRawTestDb());
    await port.transaction(async (tx) => {
      await lockKeysInOrder(tx, ["self", "company:a"]);
      expect(await tx.query("SELECT 1 AS one")).toEqual([{ one: 1 }]);
    }, { mode: "write" });
  });
});
