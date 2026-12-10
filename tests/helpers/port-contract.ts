/**
 * DB の口 (DbPort) の、 SQLite と Postgres で同じでなければならない振る舞い (spec/design/db-port.md §15.8)。
 *
 * 同じ確かめを両方の口で回す。 SQLite は port-contract.test.ts (いつもの実行)、 Postgres は
 * port-contract.pg.test.ts (TEST_DATABASE_URL のある実行) から呼ぶ。 表は呼ぶたびに作り直す。
 *
 * SRP: 口の契約の確かめを並べることだけ。 口の開き方は呼ぶ側。
 */

import { expect, it } from "vitest";
import { dialectOf } from "../../src/db/port/dialect.js";
import { queryOne } from "../../src/db/port/db-port.js";
import type { DbPort } from "../../src/db/port/types.js";

const TABLE = "port_contract_items";

async function resetTable(port: DbPort): Promise<void> {
  await port.transaction(async (tx) => {
    await tx.exec(`DROP TABLE IF EXISTS ${TABLE}`);
    await tx.exec(
      `CREATE TABLE ${TABLE} (id TEXT PRIMARY KEY, amount INTEGER NOT NULL, ratio REAL, note TEXT, created_at TEXT NOT NULL)`,
    );
  }, { mode: "write" });
}

/** 口の契約の確かめを、 呼んだ describe の中に並べる。 `port()` は beforeAll などで開いた口を返す。 */
export function definePortContract(port: () => DbPort): void {
  it("binds ? placeholders and returns integers and reals as numbers", async () => {
    const db = port();
    await resetTable(db);
    await db.transaction(async (tx) => {
      await tx.exec(`INSERT INTO ${TABLE} (id, amount, ratio, note, created_at) VALUES (?, ?, ?, ?, ?)`, ["a", 3, 0.5, "it's ? not a placeholder", "2026-01-01T00:00:00Z"]);
      await tx.exec(`INSERT INTO ${TABLE} (id, amount, ratio, note, created_at) VALUES (?, ?, ?, ?, ?)`, ["b", 4, null, null, "2026-01-02T00:00:00Z"]);
    }, { mode: "write" });
    const rows = await db.query(`SELECT id, amount, ratio, note FROM ${TABLE} WHERE amount >= ? ORDER BY id`, [3]);
    expect(rows).toEqual([
      { id: "a", amount: 3, ratio: 0.5, note: "it's ? not a placeholder" },
      { id: "b", amount: 4, ratio: null, note: null },
    ]);
    const total = await queryOne<{ total: number }>(db, `SELECT SUM(amount) AS total FROM ${TABLE}`);
    expect(Number(total?.total)).toBe(7);
  });

  it("reports the number of changed rows", async () => {
    const db = port();
    await resetTable(db);
    await db.exec(`INSERT INTO ${TABLE} (id, amount, created_at) VALUES (?, ?, ?), (?, ?, ?)`, ["a", 1, "t", "b", 2, "t"]);
    const result = await db.exec(`UPDATE ${TABLE} SET amount = amount + 1 WHERE amount > ?`, [0]);
    expect(result.changes).toBe(2);
  });

  it("rolls back every statement of a transaction that throws", async () => {
    const db = port();
    await resetTable(db);
    await expect(db.transaction(async (tx) => {
      await tx.exec(`INSERT INTO ${TABLE} (id, amount, created_at) VALUES (?, ?, ?)`, ["a", 1, "t"]);
      throw new Error("abort");
    }, { mode: "write" })).rejects.toThrow("abort");
    expect(await db.query(`SELECT id FROM ${TABLE}`)).toEqual([]);
  });

  it("rejects a duplicate key and keeps the earlier row", async () => {
    const db = port();
    await resetTable(db);
    await db.exec(`INSERT INTO ${TABLE} (id, amount, created_at) VALUES (?, ?, ?)`, ["a", 1, "t"]);
    await expect(db.exec(`INSERT INTO ${TABLE} (id, amount, created_at) VALUES (?, ?, ?)`, ["a", 2, "t"])).rejects.toThrow();
    expect(await db.query(`SELECT id, amount FROM ${TABLE}`)).toEqual([{ id: "a", amount: 1 }]);
  });

  it("upserts with ON CONFLICT DO UPDATE", async () => {
    const db = port();
    await resetTable(db);
    const upsert = `INSERT INTO ${TABLE} (id, amount, created_at) VALUES (?, ?, ?)
      ON CONFLICT(id) DO UPDATE SET amount = ${TABLE}.amount + excluded.amount`;
    await db.exec(upsert, ["a", 1, "t"]);
    await db.exec(upsert, ["a", 5, "t"]);
    expect(await db.query(`SELECT amount FROM ${TABLE} WHERE id = ?`, ["a"])).toEqual([{ amount: 6 }]);
  });

  it("reads and rewrites JSON text through the dialect", async () => {
    const db = port();
    await resetTable(db);
    await db.exec(`INSERT INTO ${TABLE} (id, amount, note, created_at) VALUES (?, 0, ?, 't')`, ["a", JSON.stringify({ name: "x", count: 2, on: true })]);
    const dialect = dialectOf(db);
    const read = await queryOne<{ name: string; total: number; enabled: number }>(db, `SELECT ${dialect.jsonText("note", "$.name")} AS name,
      ${dialect.jsonNumber("note", "$.count")} AS total, ${dialect.jsonBoolean("note", "$.on")} AS enabled FROM ${TABLE}`);
    expect(read).toEqual({ name: "x", total: 2, enabled: 1 });
    await db.exec(`UPDATE ${TABLE} SET note = ${dialect.jsonSet("note", [{ path: "$.name", value: "?", type: "text" }])} WHERE id = ?`, ["y", "a"]);
    const note = await queryOne<{ note: string }>(db, `SELECT note FROM ${TABLE} WHERE id = ?`, ["a"]);
    expect(JSON.parse(note!.note)).toEqual({ name: "y", count: 2, on: true });
  });

  it("reads inside a read transaction", async () => {
    const db = port();
    await resetTable(db);
    await db.exec(`INSERT INTO ${TABLE} (id, amount, created_at) VALUES (?, ?, ?)`, ["a", 1, "t"]);
    const seen = await db.transaction(async (tx) => {
      expect(tx.mode).toBe("read");
      return await tx.query(`SELECT id FROM ${TABLE}`);
    }, { mode: "read" });
    expect(seen).toEqual([{ id: "a" }]);
  });
}
