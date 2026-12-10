import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { lockKeysInOrder } from "./advisory-locks.js";
import type { DbPort } from "./types.js";
import { openTestPort, useEmptyPostgres } from "../../../tests/helpers/postgres.js";

// spec/feature/org-key-budget.md §6.3。 書き込み全体のロック (serializeWrites) を外した口 2 本で、 助言ロックだけの
// 振る舞いを確かめる。 TEST_DATABASE_URL が無ければ beforeAll で落ちる。
describe("advisory locks on Postgres", () => {
  const database = useEmptyPostgres();
  let first: DbPort;
  let second: DbPort;
  beforeAll(async () => {
    first = await openTestPort(database.url, { serializeWrites: false });
    second = await openTestPort(database.url, { serializeWrites: false });
  });
  afterAll(async () => {
    await first?.close();
    await second?.close();
  });

  it("makes a second transaction wait for the same key until the first commits", async () => {
    const order: string[] = [];
    let markLocked!: () => void;
    const locked = new Promise<void>((resolve) => {
      markLocked = resolve;
    });
    // 待つのは DB の中 (pg_sleep) だけにする (トランザクションの中で DB 以外を待たない決まり)。
    const holder = first.transaction(async (tx) => {
      await lockKeysInOrder(tx, ["org-budget:tier:company:a"]);
      order.push("first locked");
      markLocked();
      await tx.query("SELECT pg_sleep(0.5) AS slept");
      order.push("first commits");
    }, { mode: "write" });
    await locked;
    const waiter = second.transaction(async (tx) => {
      await lockKeysInOrder(tx, ["org-budget:tier:company:a"]);
      order.push("second locked");
    }, { mode: "write" });
    await Promise.all([holder, waiter]);
    expect(order).toEqual(["first locked", "first commits", "second locked"]);
  });

  it("does not deadlock when two transactions ask for the same keys in opposite orders", async () => {
    const keys = ["org-budget:tier:person:p", "org-budget:tier:company:c", "org-budget:reconcile"];
    const runs = Array.from({ length: 8 }, (_, index) => (index % 2 === 0 ? first : second).transaction(async (tx) => {
      await lockKeysInOrder(tx, index % 2 === 0 ? keys : [...keys].reverse());
      await tx.query("SELECT pg_sleep(0.02) AS slept");
    }, { mode: "write" }));
    await expect(Promise.all(runs)).resolves.toHaveLength(8);
  });

  it("does not block different keys", async () => {
    const order: string[] = [];
    let markLocked!: () => void;
    const locked = new Promise<void>((resolve) => {
      markLocked = resolve;
    });
    const holder = first.transaction(async (tx) => {
      await lockKeysInOrder(tx, ["org-budget:tier:company:a"]);
      markLocked();
      await tx.query("SELECT pg_sleep(0.5) AS slept");
      order.push("first commits");
    }, { mode: "write" });
    await locked;
    await second.transaction(async (tx) => {
      await lockKeysInOrder(tx, ["org-budget:tier:company:b"]);
      order.push("second locked");
    }, { mode: "write" });
    await holder;
    expect(order).toEqual(["second locked", "first commits"]);
  });
});
