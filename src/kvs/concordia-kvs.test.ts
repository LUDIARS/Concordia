import { inspect } from "node:util";
import { describe, expect, it } from "vitest";
import { FakeKvs, recordingKvsLog } from "../../tests/helpers/fake-kvs.js";
import { createConcordiaKvs, NO_KVS, openConcordiaKvs } from "./concordia-kvs.js";
import { kvsClientOptions, openKvsConnections, type KvsDriver, type KvsDriverConnection } from "./kvs-connection.js";
import { createKvsPort } from "./kvs-port.js";
import { KvsSchemaError } from "./kvs-schema.js";
import { KVS_DISABLED, KvsTarget, resolveKvsTarget } from "./kvs-target.js";

const URL_VALUE = "redis://kvs-user:pw-for-tests@kvs.invalid:6379";

describe("KVS を使うか (SPEC-CC-KVS-TARGET)", () => {
  it("既定は使わない。 off も使わない", () => {
    expect(resolveKvsTarget({})).toBe(KVS_DISABLED);
    expect(resolveKvsTarget({ CONCORDIA_KVS: "off", CONCORDIA_KVS_URL: URL_VALUE })).toBe(KVS_DISABLED);
  });

  it("on は URL が要る。 ほかの値は止める", () => {
    expect(() => resolveKvsTarget({ CONCORDIA_KVS: "on" })).toThrow(/CONCORDIA_KVS_URL/);
    expect(() => resolveKvsTarget({ CONCORDIA_KVS: "yes", CONCORDIA_KVS_URL: URL_VALUE })).toThrow(/'on' or 'off'/);
    const target = resolveKvsTarget({ CONCORDIA_KVS: "ON", CONCORDIA_KVS_URL: URL_VALUE });
    expect(target.kind).toBe("kvs");
  });

  it("接続 URL は目標の外 (JSON・文字列・inspect) に出さない", () => {
    const target = new KvsTarget(URL_VALUE);
    expect(JSON.stringify(target)).not.toContain("pw-for-tests");
    expect(String(target)).not.toContain("pw-for-tests");
    expect(inspect(target)).not.toContain("pw-for-tests");
    expect(target.connectionUrl()).toBe(URL_VALUE);
  });
});

describe("KVS の接続 (SPEC-CC-KVS-TARGET)", () => {
  it("ready check を切り、 コマンドの接続は溜めずに 2 秒で打ち切る。 購読の接続だけ溜める", () => {
    const client = kvsClientOptions("client");
    const subscriber = kvsClientOptions("subscriber");
    expect(client).toMatchObject({ enableReadyCheck: false, lazyConnect: true, enableOfflineQueue: false, commandTimeout: 2_000, maxRetriesPerRequest: 1 });
    expect(subscriber).toMatchObject({ enableReadyCheck: false, enableOfflineQueue: true });
    expect(subscriber).not.toHaveProperty("commandTimeout");
    expect((client.retryStrategy as (n: number) => number)(100)).toBe(5_000);
  });

  it("要る役の接続だけ作り、 状態を伝え、 誤りの中身は捨てる。 閉じると quit する", async () => {
    const created: Array<{ url: string; options: Record<string, unknown>; handlers: Map<string, (...args: unknown[]) => void>; quit: number }> = [];
    const Driver = function (this: unknown, url: string, options: Record<string, unknown>) {
      const record = { url, options, handlers: new Map<string, (...args: unknown[]) => void>(), quit: 0 };
      created.push(record);
      return {
        on: (event: string, listener: (...args: unknown[]) => void) => { record.handlers.set(event, listener); },
        connect: async () => undefined,
        quit: async () => { record.quit += 1; },
        disconnect: () => undefined,
      } as unknown as KvsDriverConnection;
    } as unknown as KvsDriver;
    const states: string[] = [];
    const connections = await openKvsConnections(new KvsTarget(URL_VALUE), { driver: Driver, subscribe: true, onStatus: (role, state) => states.push(`${role}:${state}`) });
    expect(created.map((c) => c.options.enableOfflineQueue)).toEqual([false, true]);
    created[0]!.handlers.get("ready")!();
    created[1]!.handlers.get("error")!(new Error(`connect failed ${URL_VALUE}`));
    expect(states).toEqual(["client:ready", "subscriber:down"]);
    await connections.close();
    expect(created.map((c) => c.quit)).toEqual([1, 1]);
  });
});

describe("失敗を投げない KVS (SPEC-CC-KVS-FAILURE)", () => {
  it("使わない設定では NO_KVS を返し、 接続を作らない (driver を読み込まない)", async () => {
    let connects = 0;
    const kvs = await openConcordiaKvs({ env: {}, connect: async () => { connects += 1; throw new Error("unexpected"); } });
    expect(kvs).toBe(NO_KVS);
    expect(connects).toBe(0);
    expect(await NO_KVS.call("x", async () => 1, 0)).toBe(0);
  });

  it("接頭辞は接続する前に確かめる", async () => {
    let connects = 0;
    await expect(openConcordiaKvs({ target: new KvsTarget(URL_VALUE), prefix: "other:", connect: async () => { connects += 1; throw new Error("unexpected"); } })).rejects.toThrow(KvsSchemaError);
    expect(connects).toBe(0);
  });

  it("開くと、 つながる前に届いた状態も反映する", async () => {
    const fake = new FakeKvs();
    const kvs = await openConcordiaKvs({
      target: new KvsTarget(URL_VALUE),
      log: recordingKvsLog(),
      connect: async (_target, options) => {
        options.onStatus?.("client", "ready");
        return { client: fake.client(), subscriber: null, close: async () => undefined };
      },
    });
    expect(kvs.enabled).toBe(true);
    expect(kvs.available()).toBe(true);
    expect(kvs.listening()).toBe(false);
  });

  it("コマンドの失敗は既定の値を返し、 落ちた・戻ったの変わり目だけを記録する", async () => {
    const fake = new FakeKvs();
    const log = recordingKvsLog();
    const kvs = createConcordiaKvs({ port: createKvsPort({ client: fake.client() }), log });
    fake.down = true;
    const read = (label: string) => kvs.call(label, (port) => port.getString("sessionPresence", "sess-1"), "fallback");
    expect(await read("a")).toBe("fallback");
    expect(await read("b")).toBe("fallback");
    fake.down = false;
    expect(await read("c")).toBeNull();
    expect(log.lines).toEqual([
      { level: "warn", message: "kvs_unavailable operation=a" },
      { level: "info", message: "kvs_restored" },
    ]);
  });

  it("許可リストに合わない書き込みは error で記録し、 値は記録しない", async () => {
    const fake = new FakeKvs();
    const log = recordingKvsLog();
    const kvs = createConcordiaKvs({ port: createKvsPort({ client: fake.client() }), log });
    const result = await kvs.call("bad", (port) => port.setString("sessionPresence", "sess-1", "free text body", { ttlMs: 60_000 }), false);
    expect(result).toBe(false);
    expect(log.lines).toHaveLength(1);
    expect(log.lines[0]!.level).toBe("error");
    expect(log.lines[0]!.message).toMatch(/^kvs_write_rejected operation=bad/);
    expect(log.lines[0]!.message).not.toContain("free text body");
    expect(fake.commands).toEqual([]);
  });

  it("購読の接続がつながり直したら購読し直す", async () => {
    const fake = new FakeKvs();
    const subscriber = fake.subscriber();
    const port = createKvsPort({ client: fake.client(), subscriber });
    const kvs = createConcordiaKvs({ port, subscribes: true, log: recordingKvsLog() });
    await port.subscribeEvents(() => undefined);
    const before = subscriber.subscribeCalls;
    kvs.connectionStatus("subscriber", "down");
    kvs.connectionStatus("subscriber", "ready");
    await new Promise((resolve) => setImmediate(resolve));
    expect(subscriber.subscribeCalls).toBe(before + 1);
    expect(kvs.listening()).toBe(true);
  });
});
