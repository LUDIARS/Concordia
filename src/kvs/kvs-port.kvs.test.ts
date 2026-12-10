/**
 * 本物の KVS (garnet-test か CI の Redis) で口を確かめる (spec/feature/kvs-signals.md の SPEC-CC-KVS-PORT)。
 *
 * TEST_KVS_URL が要る。 いつもの実行 (vitest.config.ts) はこれを読まない (`npm run test:kvs`、 Augur では `kvs` の bus)。
 * キーはテストごとの接頭辞 (`@ludiars/test-db` の useKeyPrefix) の下に置き、 終わったら消える。
 */
import { afterAll, beforeAll, describe, expect, it } from "vitest";
import { useKeyPrefix } from "@ludiars/test-db/vitest";
import { EventBus, type ConcordiaEvent } from "../events.js";
import { createConcordiaKvs } from "./concordia-kvs.js";
import { startEventRelay } from "./event-relay.js";
import { kvsClientOptions, loadKvsDriver, type KvsDriverConnection } from "./kvs-connection.js";
import { createKvsPort, type KvsPort } from "./kvs-port.js";
import { KvsSchemaError } from "./kvs-schema.js";
import { acquireSpeedLock } from "./speed-lock.js";

const keys = useKeyPrefix({ namespace: "concordia" });
const connections: KvsDriverConnection[] = [];
let port: KvsPort;

async function connect(role: "client" | "subscriber"): Promise<KvsDriverConnection> {
  const Driver = await loadKvsDriver();
  const connection = new Driver(keys.url, kvsClientOptions(role));
  connection.on("error", () => undefined);
  await connection.connect();
  connections.push(connection);
  return connection;
}

const flushLater = (ms = 200) => new Promise((resolve) => setTimeout(resolve, ms));

beforeAll(async () => {
  port = createKvsPort({ client: await connect("client"), prefix: keys.prefix });
});

afterAll(async () => {
  for (const connection of connections.splice(0)) await connection.quit().catch(() => connection.disconnect());
});

describe("本物の KVS での口", () => {
  it("TTL を付けて書き、 hash と数は MULTI で TTL まで付く", async () => {
    expect(await port.setString("sessionPresence", "sess-1", "100", { ttlMs: 60_000 })).toBe(true);
    expect(await port.getString("sessionPresence", "sess-1")).toBe("100");
    await port.writeHash("codexRateCache", null, { used5h: 12.5, plan: "pro", observedAt: 5 }, { ttlMs: 60_000 });
    expect(await port.readHash("codexRateCache", null)).toEqual({ used5h: 12.5, plan: "pro", observedAt: 5 });
    expect(await port.increment("consultLimitEpoch", null, { ttlMs: 3_600_000 })).toBe(1);
    const raw = connections[0]!;
    for (const key of [`${keys.prefix}presence:session:sess-1`, `${keys.prefix}cache:codex-rate`, `${keys.prefix}consult:limit:epoch`]) {
      const ttl = await (raw as unknown as { pttl(key: string): Promise<number> }).pttl(key);
      expect(ttl, key).toBeGreaterThan(0);
    }
  });

  it("TTL の無い書き込み・許可の無い項目は送らずに断る", async () => {
    await expect(port.setString("sessionPresence", "sess-2", "100", { ttlMs: undefined as unknown as number })).rejects.toThrow(KvsSchemaError);
    await expect(port.writeHash("codexRateCache", null, { prompt: "x" } as never, { ttlMs: 60_000 })).rejects.toThrow(KvsSchemaError);
    expect(await port.getString("sessionPresence", "sess-2")).toBeNull();
  });

  it("速さのための排他は 1 つだけが取れる", async () => {
    const kvs = createConcordiaKvs({ port, log: { info: () => {}, warn: () => {}, error: () => {} } });
    kvs.connectionStatus("client", "ready");
    const first = await acquireSpeedLock(kvs, "codex-rate-limits", 5_000);
    expect(first?.held).toBe(true);
    expect(await acquireSpeedLock(kvs, "codex-rate-limits", 5_000)).toBeNull();
    await first!.release();
    expect((await acquireSpeedLock(kvs, "codex-rate-limits", 5_000))?.held).toBe(true);
  });

  it("出したイベントを別の接続の購読で受ける", async () => {
    const subscriberPort = createKvsPort({ client: await connect("client"), subscriber: await connect("subscriber"), prefix: keys.prefix });
    const mainKvs = createConcordiaKvs({ port: subscriberPort, subscribes: true, log: { info: () => {}, warn: () => {}, error: () => {} } });
    const workerKvs = createConcordiaKvs({ port, log: { info: () => {}, warn: () => {}, error: () => {} } });
    const mainBus = new EventBus();
    const workerBus = new EventBus();
    const seen: ConcordiaEvent[] = [];
    mainBus.subscribe((event) => { seen.push(event); });
    await startEventRelay({ kvs: mainKvs, bus: mainBus, mode: "subscribe" });
    await startEventRelay({ kvs: workerKvs, bus: workerBus, mode: "publish" });
    await subscriberPort.resubscribe();
    workerBus.emit({ type: "session.lost", session_id: "sess-3", ts: 7 });
    await flushLater();
    expect(seen).toEqual([{ type: "session.lost", session_id: "sess-3", ts: 7 }]);
  });
});
