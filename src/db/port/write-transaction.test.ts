import { describe, expect, it } from "vitest";

import { makeRawTestDb } from "../../../tests/helpers/db.js";
import { DbPortMisuseError } from "./errors.js";
import { createSqliteDbPort } from "./sqlite-driver.js";
import type { DbPort, DbQueryable } from "./types.js";
import { inWriteTransaction } from "./write-transaction.js";

function portWithTable(): DbPort {
  const db = makeRawTestDb();
  db.exec("CREATE TABLE kv (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
  return createSqliteDbPort(db);
}

async function keys(db: DbQueryable): Promise<string[]> {
  return (await db.query<{ key: string }>("SELECT key FROM kv ORDER BY key")).map((row) => row.key);
}

describe("inWriteTransaction", () => {
  it("opens a write transaction on the port and rolls every write back when the work fails", async () => {
    const port = portWithTable();
    await expect(inWriteTransaction(port, async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES ('a', '1')");
      await tx.exec("INSERT INTO kv (key, value) VALUES ('b', '1')");
      throw new Error("later step failed");
    })).rejects.toThrow("later step failed");
    expect(await keys(port)).toEqual([]);

    const result = await inWriteTransaction(port, async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES ('a', '1')");
      return "done";
    });
    expect(result).toBe("done");
    expect(await keys(port)).toEqual(["a"]);
  });

  it("joins a write transaction the caller already opened instead of nesting one", async () => {
    const port = portWithTable();
    await expect(port.transaction(async (tx) => {
      await inWriteTransaction(tx, async (inner) => {
        expect(inner).toBe(tx);
        await inner.exec("INSERT INTO kv (key, value) VALUES ('inner', '1')");
      });
      await tx.exec("INSERT INTO kv (key, value) VALUES ('outer', '1')");
      throw new Error("outer failed");
    }, { mode: "write" })).rejects.toThrow("outer failed");
    // 内側の書き込みも外側のトランザクションの一部なので、 一緒に戻る。
    expect(await keys(port)).toEqual([]);
  });

  it("refuses to write inside a read transaction", async () => {
    const port = portWithTable();
    await port.transaction(async (tx) => {
      await expect(inWriteTransaction(tx, async () => "never")).rejects.toThrow(DbPortMisuseError);
    }, { mode: "read" });
  });
});
