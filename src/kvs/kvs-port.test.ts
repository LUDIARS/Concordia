import { describe, expect, it } from "vitest";
import { FakeKvs } from "../../tests/helpers/fake-kvs.js";
import { checkKeyPrefix, createKvsPort, PRODUCTION_KEY_PREFIX } from "./kvs-port.js";
import { KvsSchemaError } from "./kvs-schema.js";

const HASH = "a".repeat(64);

function port(fake = new FakeKvs(), prefix?: string) {
  return { fake, port: createKvsPort({ client: fake.client(), subscriber: fake.subscriber(), ...(prefix ? { prefix } : {}) }) };
}

describe("KVS の口 (SPEC-CC-KVS-PORT)", () => {
  it("TTL の無い書き込みは断り、 KVS には何も送らない", async () => {
    const { fake, port: kvs } = port();
    await expect(kvs.setString("sessionPresence", "sess-1", "100", { ttlMs: undefined as unknown as number })).rejects.toThrow(KvsSchemaError);
    await expect(kvs.writeHash("codexRateCache", null, { used5h: 10, observedAt: 1 }, { ttlMs: Number.NaN })).rejects.toThrow(KvsSchemaError);
    await expect(kvs.increment("consultLimitEpoch", null, { ttlMs: undefined as unknown as number })).rejects.toThrow(KvsSchemaError);
    expect(fake.commands).toEqual([]);
  });

  it("種類の範囲の外の TTL は断る", async () => {
    const { fake, port: kvs } = port();
    await expect(kvs.setString("sessionPresence", "sess-1", "100", { ttlMs: 10 * 60_000 })).rejects.toThrow(/TTL/);
    await expect(kvs.increment("consultLimitMark", `0:person_day:${HASH}`, { ttlMs: 26 * 3_600_000 })).rejects.toThrow(/TTL/);
    expect(fake.commands).toEqual([]);
  });

  it("許可リストに無い項目・形の合わない値・種類に無い id は断る", async () => {
    const { fake, port: kvs } = port();
    await expect(kvs.writeHash("codexRateCache", null, { used5h: 1, prompt: "hello" } as never, { ttlMs: 60_000 })).rejects.toThrow(/does not allow the field 'prompt'/);
    await expect(kvs.writeHash("codexRateCache", null, { plan: "Has Spaces" }, { ttlMs: 60_000 })).rejects.toThrow(KvsSchemaError);
    await expect(kvs.setString("sessionPresence", "sess-1", "not-a-time", { ttlMs: 60_000 })).rejects.toThrow(KvsSchemaError);
    await expect(kvs.setString("speedLock", "unknown-lock", "ab".repeat(8), { ttlMs: 5_000 })).rejects.toThrow(KvsSchemaError);
    await expect(kvs.setString("nope" as never, null, "1", { ttlMs: 5_000 })).rejects.toThrow(/Unknown KVS key kind/);
    expect(fake.commands).toEqual([]);
  });

  it("人の platform ID の形の id は断る (生の ID を KVS に置かない)", async () => {
    const { fake, port: kvs } = port();
    await expect(kvs.setString("sessionPresence", "123456789012345678", "100", { ttlMs: 60_000 })).rejects.toThrow(KvsSchemaError);
    await expect(kvs.setString("sessionPresence", "U0123ABCDE", "100", { ttlMs: 60_000 })).rejects.toThrow(KvsSchemaError);
    await expect(kvs.increment("consultLimitMark", "0:person_day:123456789012345678", { ttlMs: 60_000 })).rejects.toThrow(KvsSchemaError);
    expect(fake.commands).toEqual([]);
  });

  it("書いたキーにはすべて TTL があり、 接頭辞の下に置く", async () => {
    const { fake, port: kvs } = port();
    expect(await kvs.setString("sessionPresence", "sess-1", "100", { ttlMs: 60_000 })).toBe(true);
    await kvs.writeHash("codexRateCache", null, { used5h: 12.5, plan: "pro", observedAt: 5 }, { ttlMs: 240_000 });
    expect(await kvs.increment("consultLimitMark", `3:person_month:${HASH}`, { ttlMs: 3_600_000 })).toBe(1);
    expect(fake.keysWithoutTtl()).toEqual([]);
    expect([...fake.entries.keys()].sort()).toEqual([
      "concordia:cache:codex-rate",
      `concordia:consult:limit:3:person_month:${HASH}`,
      "concordia:presence:session:sess-1",
    ]);
    expect(fake.pttl("concordia:cache:codex-rate")).toBe(240_000);
  });

  it("hash の入れ替えと TTL、 数の加算と TTL は 1 つの MULTI で送る", async () => {
    const { fake, port: kvs } = port();
    await kvs.writeHash("codexRateCache", null, { used5h: 1, observedAt: 5 }, { ttlMs: 60_000 });
    await kvs.increment("consultLimitEpoch", null, { ttlMs: 3_600_000 });
    expect(fake.commands.map((c) => c.name)).toEqual(["multi", "del", "hset", "pexpire", "multi", "incr", "pexpire"]);
  });

  it("hash を書き換えると前の項目は残らない。 読むときは許可した項目だけを数に戻して返す", async () => {
    const { fake, port: kvs } = port();
    await kvs.writeHash("codexRateCache", null, { used5h: 1, usedWeekly: 2, observedAt: 5 }, { ttlMs: 60_000 });
    await kvs.writeHash("codexRateCache", null, { used5h: 3, observedAt: 6 }, { ttlMs: 60_000 });
    fake.hset("concordia:cache:codex-rate", ["stray", "value"]);
    expect(await kvs.readHash("codexRateCache", null)).toEqual({ used5h: 3, observedAt: 6 });
  });

  it("数は足した後の数を返し、 無ければ 0 を読む", async () => {
    const { port: kvs } = port();
    expect(await kvs.readCount("consultLimitEpoch", null)).toBe(0);
    await kvs.increment("consultLimitEpoch", null, { ttlMs: 3_600_000 });
    expect(await kvs.increment("consultLimitEpoch", null, { ttlMs: 3_600_000 })).toBe(2);
    expect(await kvs.readCount("consultLimitEpoch", null)).toBe(2);
  });

  it("NX の書き込みは、 あれば書かない。 removeIfValue は自分の値のときだけ消す", async () => {
    const { port: kvs } = port();
    expect(await kvs.setString("speedLock", "codex-rate-limits", "a1".repeat(8), { ttlMs: 5_000, onlyIfAbsent: true })).toBe(true);
    expect(await kvs.setString("speedLock", "codex-rate-limits", "b2".repeat(8), { ttlMs: 5_000, onlyIfAbsent: true })).toBe(false);
    expect(await kvs.removeIfValue("speedLock", "codex-rate-limits", "b2".repeat(8))).toBe(false);
    expect(await kvs.removeIfValue("speedLock", "codex-rate-limits", "a1".repeat(8))).toBe(true);
    expect(await kvs.getString("speedLock", "codex-rate-limits")).toBeNull();
  });

  it("TTL が切れたら読めない。 extend で延ばせる", async () => {
    const { fake, port: kvs } = port();
    await kvs.setString("sessionPresence", "sess-1", "100", { ttlMs: 30_000 });
    expect(await kvs.extend("sessionPresence", "sess-1", { ttlMs: 60_000 })).toBe(true);
    fake.advance(45_000);
    expect(await kvs.getString("sessionPresence", "sess-1")).toBe("100");
    fake.advance(20_000);
    expect(await kvs.getString("sessionPresence", "sess-1")).toBeNull();
    expect(await kvs.extend("sessionPresence", "sess-1", { ttlMs: 60_000 })).toBe(false);
  });

  it("読んだ値が許可リストの形でなければ null にする", async () => {
    const { fake, port: kvs } = port();
    fake.set("concordia:presence:session:sess-1", "free text", ["PX", 10_000]);
    expect(await kvs.getString("sessionPresence", "sess-1")).toBeNull();
  });

  it("接頭辞は本番の concordia: かテストの test:...: だけを受け付ける", () => {
    expect(checkKeyPrefix(PRODUCTION_KEY_PREFIX)).toBe("concordia:");
    expect(checkKeyPrefix("test:run-1:")).toBe("test:run-1:");
    for (const bad of ["", "revisor:", "concordia", "test:", "test:UPPER:", "*", null]) {
      expect(() => checkKeyPrefix(bad)).toThrow(KvsSchemaError);
    }
    expect(() => createKvsPort({ client: new FakeKvs().client(), prefix: "other:" })).toThrow(KvsSchemaError);
  });

  it("テストの接頭辞の下に書く", async () => {
    const { fake, port: kvs } = port(new FakeKvs(), "test:c9-port:");
    await kvs.setString("sessionPresence", "sess-1", "100", { ttlMs: 60_000 });
    expect([...fake.entries.keys()]).toEqual(["test:c9-port:presence:session:sess-1"]);
  });

  it("購読の接続が無い口は購読できない", async () => {
    const kvs = createKvsPort({ client: new FakeKvs().client() });
    await expect(kvs.subscribeEvents(() => undefined)).rejects.toThrow(TypeError);
    expect(await kvs.resubscribe()).toBe(0);
  });
});
