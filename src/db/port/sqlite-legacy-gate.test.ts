import { setImmediate as waitImmediate, setTimeout as waitTimeout } from "node:timers/promises";

import { describe, expect, it } from "vitest";

import { makeRawTestDb } from "../../../tests/helpers/db.js";
import { queryOne } from "./db-port.js";
import { DbPortMisuseError, TransactionLimitError } from "./errors.js";
import { createSqliteDbPort, legacySqliteDatabase, withSqliteNative } from "./sqlite-driver.js";
import type { DbPort } from "./types.js";

function openPair() {
  const db = makeRawTestDb();
  db.exec("CREATE TABLE kv (key TEXT PRIMARY KEY, value TEXT NOT NULL)");
  const port = createSqliteDbPort(db);
  return { db, port };
}

async function keys(port: DbPort): Promise<string[]> {
  return (await port.query<{ key: string }>("SELECT key FROM kv ORDER BY key")).map((row) => row.key);
}

/** 口のトランザクションを開いたまま、 合図があるまで待つ (待つのはマイクロタスクだけ)。 */
function holdTransaction(port: DbPort) {
  let release!: () => void;
  const released = new Promise<void>((resolve) => {
    release = resolve;
  });
  let opened!: () => void;
  const isOpen = new Promise<void>((resolve) => {
    opened = resolve;
  });
  const done = port.transaction(async (tx) => {
    await tx.exec("INSERT INTO kv (key, value) VALUES ('port', '1')");
    opened();
    await released;
    await tx.exec("INSERT INTO kv (key, value) VALUES ('port2', '1')");
  });
  return { isOpen, release, done };
}

describe("legacy synchronous access next to the database port", () => {
  it("leaves direct calls alone while no port transaction is open", async () => {
    const { db, port } = openPair();
    db.prepare("INSERT INTO kv (key, value) VALUES (?, ?)").run("legacy", "1");
    db.transaction(() => {
      db.prepare("INSERT INTO kv (key, value) VALUES (?, ?)").run("legacy-tx", "1");
    }).immediate();
    db.exec("INSERT INTO kv (key, value) VALUES ('legacy-exec', '1')");
    expect(db.pragma("foreign_keys", { simple: true })).toBeTypeOf("number");
    expect(await keys(port)).toEqual(["legacy", "legacy-exec", "legacy-tx"]);
    expect(legacySqliteDatabase(port)).toBe(db);
  });

  it("refuses a direct call from another caller while a port transaction is open, without touching it", async () => {
    const { db, port } = openPair();
    // 既存の repo は文を作って持ち回る。 作った後の文の実行も見張る。
    const cached = db.prepare("INSERT INTO kv (key, value) VALUES (?, ?)");
    const held = holdTransaction(port);
    await held.isOpen;
    expect(() => cached.run("intruder", "1")).toThrow(DbPortMisuseError);
    expect(() => db.prepare("SELECT 1").get()).toThrow(DbPortMisuseError);
    expect(() => db.exec("DELETE FROM kv")).toThrow(DbPortMisuseError);
    expect(() => db.pragma("user_version")).toThrow(DbPortMisuseError);
    // org-budget の予約と同じ BEGIN IMMEDIATE の書き方。 中身は走らず、 口のトランザクションは残る。
    expect(() => db.transaction(() => {
      db.prepare("INSERT INTO kv (key, value) VALUES ('nested', '1')").run();
    }).immediate()).toThrow(DbPortMisuseError);
    held.release();
    await held.done;
    expect(await keys(port)).toEqual(["port", "port2"]);
    // 口のトランザクションが終われば、 直接の呼び出しは元どおり通る (BEGIN IMMEDIATE も)。
    db.transaction(() => cached.run("after", "1")).immediate();
    expect(await keys(port)).toEqual(["after", "port", "port2"]);
  });

  it("lets a reader's continuation finish its direct calls before a transaction asked for in the same turn begins", async () => {
    const { db, port } = openPair();
    // 口の読み取りを待ってから同期の repo を呼ぶ処理 (移行の途中によくある形) と、 同じ回に頼まれた
    // トランザクション。 BEGIN が頼まれた場で出ると、 読み取りの続きが開いたトランザクションの間に走って止められる。
    const reader = (async () => {
      await keys(port);
      db.prepare("INSERT INTO kv (key, value) VALUES (?, ?)").run("legacy", "1");
    })();
    const written = port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES ('port', '1')");
    }, { mode: "write" });
    await Promise.all([reader, written]);
    expect(await keys(port)).toEqual(["legacy", "port"]);
  });

  it("refuses the raw connection inside the transaction callback and rolls the transaction back", async () => {
    const { db, port } = openPair();
    await expect(port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES ('port', '1')");
      db.prepare("INSERT INTO kv (key, value) VALUES ('raw', '1')").run();
    })).rejects.toThrow(DbPortMisuseError);
    expect(await keys(port)).toEqual([]);
  });

  it("lets frozen SQLite migrations use the raw connection inside a transaction", async () => {
    const { port } = openPair();
    await port.transaction((tx) => {
      withSqliteNative(tx, (database) => {
        database.exec("CREATE TABLE extra (id INTEGER)");
        database.prepare("INSERT INTO kv (key, value) VALUES ('native', '1')").run();
        database.transaction(() => database.prepare("INSERT INTO extra (id) VALUES (1)").run())();
      });
    });
    expect(await keys(port)).toEqual(["native"]);
    expect(await queryOne(port, "SELECT id FROM extra")).toEqual({ id: 1 });
  });

  it("rejects asynchronous work on the raw connection", async () => {
    const { port } = openPair();
    await expect(port.transaction((tx) => {
      withSqliteNative(tx, async () => undefined);
    })).rejects.toThrow(TypeError);
  });

  it("refuses a second port on the same connection and the legacy bridge on foreign ports", async () => {
    const { db, port } = openPair();
    expect(() => createSqliteDbPort(db)).toThrow(DbPortMisuseError);
    const foreign = { ...port, kind: "postgres" } as DbPort;
    expect(() => legacySqliteDatabase(foreign)).toThrow(TypeError);
  });
});

describe("SQLite transactions do not wait for anything but the database", () => {
  it("fails and rolls back a transaction that yields to the event loop (timer)", async () => {
    const { port } = openPair();
    const error = await port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES ('slow', '1')");
      await waitTimeout(1);
      await tx.exec("INSERT INTO kv (key, value) VALUES ('slow2', '1')");
    }).catch((caught: unknown) => caught);
    expect(error).toBeInstanceOf(TransactionLimitError);
    expect((error as TransactionLimitError).reason).toBe("yielded");
    expect(await keys(port)).toEqual([]);
  });

  it("rolls back even when a timer is due before the next immediate", async () => {
    const { port } = openPair();
    await expect(port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES ('due', '1')");
      const timer = waitTimeout(1);
      // 同じコールバックの中でタイマーを満期にし、次の check より先に再開させる。
      Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 5);
      await timer;
    })).rejects.toMatchObject({ reason: "yielded" });
    expect(await keys(port)).toEqual([]);
  });

  it("fails at the end when the callback yields after its last operation", async () => {
    const { port } = openPair();
    const error = await port.transaction(async (tx) => {
      await tx.exec("INSERT INTO kv (key, value) VALUES ('late', '1')");
      await waitImmediate();
    }).catch((caught: unknown) => caught);
    expect((error as TransactionLimitError).reason).toBe("yielded");
    expect(await keys(port)).toEqual([]);
  });

  it("does not count time spent waiting for the turn before the transaction began", async () => {
    const { port } = openPair();
    const held = holdTransaction(port);
    await held.isOpen;
    const second = port.transaction((tx) => tx.exec("INSERT INTO kv (key, value) VALUES ('second', '1')"));
    held.release();
    await held.done;
    await second;
    // 待っている間にイベントループが回っても、 始まった後に戻らなければ通る。
    await waitTimeout(1);
    await port.transaction((tx) => tx.exec("INSERT INTO kv (key, value) VALUES ('third', '1')"));
    expect(await keys(port)).toEqual(["port", "port2", "second", "third"]);
  });
});
