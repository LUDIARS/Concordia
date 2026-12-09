import { describe, expect, it } from "vitest";

import { makeTestDbPort } from "../../../tests/helpers/db.js";
import { createDbPort, queryOne } from "./db-port.js";
import { DbPortMisuseError, TransactionClosedError, TransactionLimitError } from "./errors.js";
import { createSqliteDbPort } from "./sqlite-driver.js";
import type { DbDriver, DbDriverConnection, DbPort, DbTransaction } from "./types.js";
import { makeRawTestDb } from "../../../tests/helpers/db.js";

/** テストで進める時計。 */
function manualClock(): (() => number) & { advance(ms: number): void } {
  let now = 1_000;
  const clock = (() => now) as (() => number) & { advance(ms: number): void };
  clock.advance = (ms: number) => {
    now += ms;
  };
  return clock;
}

/** 表 1 つだけの DB に口を付ける。 */
function portWithTable(options: Parameters<typeof createSqliteDbPort>[1] = {}): DbPort {
  const db = makeRawTestDb();
  db.exec("CREATE TABLE kv (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
  return createSqliteDbPort(db, options);
}

async function valueOf(port: DbPort, key: string): Promise<string | null> {
  return (await queryOne<{ value: string }>(port, "SELECT value FROM kv WHERE key = ?", [key]))?.value ?? null;
}

describe("database port", () => {
  it("runs query and exec outside a transaction", async () => {
    const port = portWithTable();
    expect(port.kind).toBe("sqlite");
    expect(await port.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["a", "1"])).toEqual({ changes: 1 });
    expect(await port.query("SELECT key, value FROM kv")).toEqual([{ key: "a", value: "1" }]);
    expect(await queryOne(port, "SELECT value FROM kv WHERE key = ?", ["missing"])).toBeNull();
  });

  it("commits a transaction and returns the callback result", async () => {
    const port = portWithTable();
    const result = await port.transaction(async (tx) => {
      expect(tx.mode).toBe("write");
      expect(tx.kind).toBe("sqlite");
      await tx.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["a", "1"]);
      return (await tx.query<{ value: string }>("SELECT value FROM kv WHERE key = ?", ["a"]))[0].value;
    });
    expect(result).toBe("1");
    expect(await valueOf(port, "a")).toBe("1");
  });

  it("rolls back and rethrows when the callback fails, and keeps working afterwards", async () => {
    const port = portWithTable();
    await expect(port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["b", "1"]);
      throw new Error("boom");
    })).rejects.toThrow("boom");
    expect(await valueOf(port, "b")).toBeNull();
    await port.transaction((tx) => tx.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["b", "2"]));
    expect(await valueOf(port, "b")).toBe("2");
  });

  it("rejects a transaction that runs past the duration limit and rolls it back", async () => {
    const clock = manualClock();
    const port = portWithTable({ clock, limits: { maxDurationMs: 100, maxIdleMs: 1_000_000 } });
    const error = await port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["c", "1"]);
      clock.advance(101);
    }).catch((caught: unknown) => caught);
    expect(error).toBeInstanceOf(TransactionLimitError);
    expect((error as TransactionLimitError).reason).toBe("duration");
    expect(await valueOf(port, "c")).toBeNull();
  });

  it("rejects a transaction that waits too long between operations", async () => {
    const clock = manualClock();
    const port = portWithTable({ clock, limits: { maxDurationMs: 1_000_000, maxIdleMs: 50 } });
    const error = await port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["d", "1"]);
      clock.advance(51);
      await tx.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["d2", "1"]);
    }).catch((caught: unknown) => caught);
    expect((error as TransactionLimitError).reason).toBe("idle");
    expect(await valueOf(port, "d")).toBeNull();
    expect(await valueOf(port, "d2")).toBeNull();
  });

  it("lets one call widen its own limits, and validates them", async () => {
    const clock = manualClock();
    const port = portWithTable({ clock, limits: { maxDurationMs: 100, maxIdleMs: 100 } });
    await port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES (?, ?)", ["e", "1"]);
      clock.advance(500);
    }, { limits: { maxDurationMs: 1_000, maxIdleMs: 1_000 } });
    expect(await valueOf(port, "e")).toBe("1");
    await expect(port.transaction(() => undefined, { limits: { maxIdleMs: 0 } })).rejects.toThrow(TypeError);
  });

  it("refuses the outer port and nested transactions inside a transaction", async () => {
    const port = portWithTable();
    await expect(port.transaction(() => port.query("SELECT 1"))).rejects.toThrow(DbPortMisuseError);
    await expect(port.transaction(() => port.exec("DELETE FROM kv"))).rejects.toThrow(DbPortMisuseError);
    await expect(port.transaction(() => port.transaction(() => undefined))).rejects.toThrow(DbPortMisuseError);
  });

  it("refuses a transaction handle after the transaction ended", async () => {
    const port = portWithTable();
    let leaked: DbTransaction | null = null;
    await port.transaction((tx) => {
      leaked = tx;
    });
    await expect(leaked!.query("SELECT 1")).rejects.toThrow(TransactionClosedError);
  });

  it("runs concurrent transactions one at a time without losing updates", async () => {
    const port = portWithTable();
    await port.exec("INSERT INTO kv (key, value) VALUES ('n', '0')");
    const increment = () => port.transaction(async (tx) => {
      const row = await queryOne<{ value: string }>(tx, "SELECT value FROM kv WHERE key = 'n'");
      await tx.exec("UPDATE kv SET value = ? WHERE key = 'n'", [String(Number(row!.value) + 1)]);
    });
    await Promise.all(Array.from({ length: 20 }, increment));
    expect(await valueOf(port, "n")).toBe("20");
  });

  it("reads in a read transaction", async () => {
    const port = portWithTable();
    await port.exec("INSERT INTO kv (key, value) VALUES ('r', 'x')");
    const value = await port.transaction(async (tx) => {
      expect(tx.mode).toBe("read");
      return (await queryOne<{ value: string }>(tx, "SELECT value FROM kv WHERE key = 'r'"))?.value;
    }, { mode: "read" });
    expect(value).toBe("x");
  });

  it("rejects unknown modes and missing callbacks", async () => {
    const port = portWithTable();
    await expect(port.transaction(() => undefined, { mode: "exclusive" as never })).rejects.toThrow(TypeError);
    await expect(port.transaction(undefined as never)).rejects.toThrow(TypeError);
  });

  it("refuses every call after close", async () => {
    const port = portWithTable();
    await port.close();
    await port.close();
    expect(port.closed).toBe(true);
    await expect(port.query("SELECT 1")).rejects.toThrow(DbPortMisuseError);
    await expect(port.transaction(() => undefined)).rejects.toThrow(DbPortMisuseError);
  });

  it("works on the migrated schema through the shared test helper", async () => {
    const { port } = makeTestDbPort();
    expect(await queryOne(port, "SELECT value FROM schema_meta WHERE key = 'version'")).not.toBeNull();
  });
});

describe("database port over a multi-connection driver", () => {
  /** 接続ごとに記録を取る偽の driver (Postgres の driver の形)。 */
  function recordingDriver(options: { failCommit?: boolean } = {}) {
    const events: string[] = [];
    const connection = (): DbDriverConnection => ({
      query: async (sql) => {
        events.push(`tx query ${sql}`);
        return [{ ok: 1 }];
      },
      exec: async (sql) => {
        events.push(`tx exec ${sql}`);
        return { changes: 1 };
      },
      commit: async () => {
        events.push("commit");
        if (options.failCommit) throw new Error("commit failed");
      },
      rollback: async () => {
        events.push("rollback");
      },
      release: () => {
        events.push("release");
      },
    });
    const driver: DbDriver = {
      kind: "postgres",
      singleConnection: false,
      query: async (sql) => {
        events.push(`query ${sql}`);
        return [];
      },
      exec: async (sql) => {
        events.push(`exec ${sql}`);
        return { changes: 0 };
      },
      begin: async (mode) => {
        events.push(`begin ${mode}`);
        return connection();
      },
      close: async () => {
        events.push("close");
      },
    };
    return { driver, events };
  }

  it("begins, commits and releases a connection per transaction", async () => {
    const { driver, events } = recordingDriver();
    const port = createDbPort(driver);
    await port.transaction(async (tx) => {
      await tx.exec("UPDATE t SET a = 1");
    }, { mode: "write" });
    await port.close();
    expect(events).toEqual(["begin write", "tx exec UPDATE t SET a = 1", "commit", "release", "close"]);
  });

  it("rolls back when the commit fails and rethrows the commit error", async () => {
    const { driver, events } = recordingDriver({ failCommit: true });
    const port = createDbPort(driver);
    await expect(port.transaction((tx) => tx.query("SELECT 1"))).rejects.toThrow("commit failed");
    expect(events).toEqual(["begin write", "tx query SELECT 1", "commit", "rollback", "release"]);
  });

  it("still refuses the outer port inside a transaction", async () => {
    const { driver } = recordingDriver();
    const port = createDbPort(driver);
    await expect(port.transaction(() => port.query("SELECT 1"))).rejects.toThrow(DbPortMisuseError);
  });
});
