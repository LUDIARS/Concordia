import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { kvConfigTable, kvConfigTransaction } from "./kv-config-table.js";

describe("設定の表の写し (kvConfigTable)", () => {
  it("トランザクションの書き込みはコミットの後に写しへ当て、 rollback した分は当てない", async () => {
    const { port } = makeTestDbPort();
    const table = kvConfigTable(port, "discord_config");
    await table.ready;
    await kvConfigTransaction(port, async (tx) => {
      await table.on(tx).set("kept", "1");
      // コミットの前は写しに出ない。
      expect(table.peek("kept")).toBeNull();
    });
    expect(table.peek("kept")).toBe("1");
    await expect(kvConfigTransaction(port, async (tx) => {
      await table.on(tx).set("dropped", "1");
      throw new Error("rollback");
    })).rejects.toThrow("rollback");
    expect(table.peek("dropped")).toBeNull();
    expect(await table.read("dropped")).toBeNull();
  });

  it("別の接続の書き込みは読み直しで写しに出て、 CAS は写しではなく DB の値で比べる", async () => {
    const { db, port } = makeTestDbPort();
    const table = kvConfigTable(port, "schema_meta");
    await table.ready;
    await table.set("key", "a");
    db.prepare("UPDATE schema_meta SET value = 'b' WHERE key = 'key'").run();
    expect(table.peek("key")).toBe("a");
    expect(await table.compareAndSwap("key", "a", "c")).toBe(false);
    await table.refresh();
    expect(table.peek("key")).toBe("b");
    expect(await table.compareAndSwap("key", "b", "c")).toBe(true);
    expect(table.peek("key")).toBe("c");
  });
});
