import { describe, expect, it } from "vitest";
import { makeTestDbPort } from "../../tests/helpers/db.js";
import { HideoutRepo } from "./hideout-repo.js";

const viewers = [{ id: "u1", reason: "requester" as const }];

describe("HideoutRepo snapshot (db-port.md §13.2)", () => {
  it("answers isChannel from the rooms read at start", async () => {
    const { port } = makeTestDbPort();
    const writer = new HideoutRepo(port);
    await writer.create({ id: "req-1", guildId: "g", requesterId: "u1", viewers });
    await writer.create({ id: "req-2", guildId: "g", requesterId: "u1", viewers });
    await writer.bindChannel("req-2", "chan-2");

    const reader = new HideoutRepo(port);
    await reader.ready;
    expect(reader.isChannel("g", "chan-2", null)).toBe(true);
    expect(reader.isChannel("g", "other", "req-1")).toBe(true);
    expect(reader.isChannel("g", "other", "req-2")).toBe(false);
    expect(reader.isChannel("other-guild", "chan-2", null)).toBe(false);
  });

  it("picks up another process's rooms on refresh and keeps its own writes through a stale refresh", async () => {
    const { port } = makeTestDbPort();
    const reader = new HideoutRepo(port);
    await reader.ready;
    const other = new HideoutRepo(port);
    await other.create({ id: "req-9", guildId: "g", requesterId: "u1", viewers });
    expect(reader.isChannel("g", "x", "req-9")).toBe(false);
    await reader.refresh();
    expect(reader.isChannel("g", "x", "req-9")).toBe(true);

    // 読み直しの読み取りの後に自分が書いても、 その読み直しの結果で消えない。
    const stale = reader.refresh();
    await reader.create({ id: "req-10", guildId: "g", requesterId: "u1", viewers });
    await reader.bindChannel("req-10", "chan-10");
    await stale;
    expect(reader.isChannel("g", "chan-10", null)).toBe(true);
    expect(reader.isChannel("g", "x", "req-10")).toBe(false);
  });

  it("stops the periodic refresh and waits for the running round", async () => {
    const { port } = makeTestDbPort();
    const reader = new HideoutRepo(port);
    await reader.ready;
    const stop = reader.startRefresh(() => undefined, 5);
    await new HideoutRepo(port).create({ id: "req-5", guildId: "g", requesterId: "u1", viewers });
    await expect.poll(() => reader.isChannel("g", "x", "req-5")).toBe(true);
    await stop();
  });
});
