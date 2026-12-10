import { describe, expect, it } from "vitest";
import { EventBus, type ConcordiaEvent } from "../events.js";
import { FakeKvs, fakeConcordiaKvs } from "../../tests/helpers/fake-kvs.js";
import { NO_KVS } from "./concordia-kvs.js";
import { startEventRelay } from "./event-relay.js";

const flush = () => new Promise((resolve) => setImmediate(resolve));

function received(bus: EventBus): ConcordiaEvent[] {
  const seen: ConcordiaEvent[] = [];
  bus.subscribe((event) => { seen.push(event); });
  return seen;
}

describe("イベントバスのプロセスの外への配信 (SPEC-CC-KVS-EVENT-RELAY)", () => {
  it("worker が出した許可の種類を本体の購読側へ届け、 出さない種類は届けない", async () => {
    const fake = new FakeKvs();
    const workerBus = new EventBus();
    const mainBus = new EventBus();
    await startEventRelay({ kvs: fakeConcordiaKvs(fake), bus: workerBus, mode: "publish" });
    await startEventRelay({ kvs: fakeConcordiaKvs(fake, { subscribe: true }), bus: mainBus, mode: "subscribe" });
    const seen = received(mainBus);
    await flush();

    workerBus.emit({ type: "delegation.run_changed", parent_session_id: "sess-1", run_id: "run-1", status: "running", ts: 5 });
    workerBus.emit({ type: "chat.posted", message_id: 1, channel: "general", author_label: "someone", ts: 6, is_actionable: false });
    await flush();

    expect(seen).toEqual([{ type: "delegation.run_changed", parent_session_id: "sess-1", run_id: "run-1", status: "running", ts: 5 }]);
    expect(fake.published).toHaveLength(1);
    expect(fake.published[0]!.message).not.toContain("someone");
  });

  it("受けたイベントは中継へ戻さず、 自分が出したものは受け直さない", async () => {
    const fake = new FakeKvs();
    const bus = new EventBus();
    const kvs = fakeConcordiaKvs(fake, { subscribe: true });
    // 同じプロセスが出しも受けもする作りの誤りがあっても、 自分の印のものは渡さない。
    await startEventRelay({ kvs, bus, mode: "publish" });
    await startEventRelay({ kvs, bus, mode: "subscribe" });
    const seen = received(bus);
    await flush();
    bus.emit({ type: "session.lost", session_id: "sess-1", ts: 1 });
    await flush();
    expect(seen).toHaveLength(1);
    expect(fake.published).toHaveLength(1);
  });

  it("本体の受けた側の emitLocal は、 本体の中継 (出す側) を通らない", async () => {
    const fake = new FakeKvs();
    const workerBus = new EventBus();
    const mainBus = new EventBus();
    await startEventRelay({ kvs: fakeConcordiaKvs(fake), bus: workerBus, mode: "publish" });
    await startEventRelay({ kvs: fakeConcordiaKvs(fake, { subscribe: true }), bus: mainBus, mode: "subscribe" });
    const relayedByMain: ConcordiaEvent[] = [];
    mainBus.registerRelay((event) => relayedByMain.push(event));
    await flush();
    workerBus.emit({ type: "session.ended", session_id: "sess-2", ts: 3 });
    await flush();
    expect(relayedByMain).toEqual([]);
  });

  it("KVS が落ちていても emit は投げず、 その場の購読側には届く", async () => {
    const fake = new FakeKvs();
    const bus = new EventBus();
    await startEventRelay({ kvs: fakeConcordiaKvs(fake), bus, mode: "publish" });
    const seen = received(bus);
    fake.down = true;
    expect(() => bus.emit({ type: "session.lost", session_id: "sess-1", ts: 1 })).not.toThrow();
    await flush();
    expect(seen).toHaveLength(1);
    expect(fake.published).toEqual([]);
  });

  it("KVS を使わないとき・役が none のときは何もつながない", async () => {
    const bus = new EventBus();
    const relays: unknown[] = [];
    const spyBus = { registerRelay: (r: unknown) => { relays.push(r); return () => undefined; }, emitLocal: (e: ConcordiaEvent) => bus.emitLocal(e) };
    expect((await startEventRelay({ kvs: NO_KVS, bus: spyBus, mode: "publish" })).mode).toBe("none");
    expect((await startEventRelay({ kvs: fakeConcordiaKvs(new FakeKvs()), bus: spyBus, mode: "none" })).mode).toBe("none");
    expect(relays).toEqual([]);
  });

  it("stop で中継を外す", async () => {
    const fake = new FakeKvs();
    const bus = new EventBus();
    const relay = await startEventRelay({ kvs: fakeConcordiaKvs(fake), bus, mode: "publish" });
    relay.stop();
    bus.emit({ type: "session.lost", session_id: "sess-1", ts: 1 });
    await flush();
    expect(fake.published).toEqual([]);
  });

  it("購読の通り道に許可リストに合わないメッセージが来ても渡さない", async () => {
    const fake = new FakeKvs();
    const bus = new EventBus();
    await startEventRelay({ kvs: fakeConcordiaKvs(fake, { subscribe: true }), bus, mode: "subscribe" });
    const seen = received(bus);
    await flush();
    fake.publishRaw("concordia:events", JSON.stringify({ origin: "ab".repeat(8), event: { type: "chat.posted", message_id: 1, ts: 1 } }));
    fake.publishRaw("concordia:events", "{");
    expect(seen).toEqual([]);
  });
});

describe("EventBus の中継の口", () => {
  it("emit は購読側と中継の両方へ、 emitLocal は購読側だけへ渡す。 中継の失敗で emit を止めない", () => {
    const bus = new EventBus();
    const local: string[] = [];
    const relayed: string[] = [];
    bus.subscribe((event) => { local.push(event.type); });
    bus.registerRelay(() => { throw new Error("relay failed"); });
    const unregister = bus.registerRelay((event) => relayed.push(event.type));
    bus.emit({ type: "ping", ts: 1 });
    bus.emitLocal({ type: "session.lost", session_id: "s", ts: 2 });
    unregister();
    bus.emit({ type: "ping", ts: 3 });
    expect(local).toEqual(["ping", "session.lost", "ping"]);
    expect(relayed).toEqual(["ping"]);
  });
});
