import { describe, expect, it } from "vitest";
import { EventBus } from "../events.js";
import { FakeKvs, recordingKvsLog } from "../../tests/helpers/fake-kvs.js";
import type { CodexRateSharedCache } from "./codex-rate-shared-cache.js";
import { NO_KVS } from "./concordia-kvs.js";
import type { KvsConnections, OpenKvsConnectionsOptions } from "./kvs-connection.js";
import { startProcessKvs } from "./process-kvs.js";

const ON = { CONCORDIA_KVS: "on", CONCORDIA_KVS_URL: "redis://concordia:hidden-kvs@kvs.invalid:6379" };

function harness() {
  const fake = new FakeKvs();
  const opened: OpenKvsConnectionsOptions[] = [];
  let closed = 0;
  const installs: Array<CodexRateSharedCache | null> = [];
  const connect = async (_target: unknown, options: OpenKvsConnectionsOptions): Promise<KvsConnections> => {
    opened.push(options);
    options.onStatus?.("client", "ready");
    if (options.subscribe) options.onStatus?.("subscriber", "ready");
    return { client: fake.client(), subscriber: options.subscribe ? fake.subscriber() : null, close: async () => { closed += 1; } };
  };
  return { fake, opened, installs, closed: () => closed, connect, install: (cache: CodexRateSharedCache | null) => { installs.push(cache); }, log: recordingKvsLog() };
}

describe("プロセスの入口での KVS (SPEC-CC-KVS-PROCESSES)", () => {
  it("既定では KVS を開かず、 写しも入れない (今までどおり)", async () => {
    const h = harness();
    const started = await startProcessKvs({ code: "concordia", bus: new EventBus(), env: {}, connect: h.connect, installCodexRateCache: h.install, log: h.log });
    expect(started.kvs).toBe(NO_KVS);
    expect(started.presence).toBeNull();
    expect(started.relay.mode).toBe("none");
    expect(h.opened).toEqual([]);
    expect(h.installs).toEqual([null]);
  });

  it("本体は購読の接続を作り、 中継を受け、 presence と写しをつなぐ。 stop で外して閉じる", async () => {
    const h = harness();
    const started = await startProcessKvs({ code: "concordia", bus: new EventBus(), env: { ...ON }, connect: h.connect, installCodexRateCache: h.install, log: h.log });
    expect(started.kvs.enabled).toBe(true);
    expect(h.opened.map((o) => o.subscribe)).toEqual([true]);
    expect(started.relay.mode).toBe("subscribe");
    expect(started.presence).not.toBeNull();
    expect(h.installs).toHaveLength(1);
    expect(h.installs[0]).not.toBeNull();
    await started.stop();
    expect(h.installs.at(-1)).toBeNull();
    expect(h.closed()).toBe(1);
    expect(JSON.stringify(h.log.lines)).not.toContain("hidden-kvs");
  });

  it("worker は購読の接続を作らずに中継を出す。 chat-worker は中継しない", async () => {
    const cost = harness();
    const costStarted = await startProcessKvs({ code: "concordia-cost", bus: new EventBus(), env: { ...ON }, connect: cost.connect, installCodexRateCache: cost.install, log: cost.log });
    expect(cost.opened.map((o) => o.subscribe)).toEqual([false]);
    expect(costStarted.relay.mode).toBe("publish");
    expect(costStarted.presence).toBeNull();
    const chat = harness();
    const chatStarted = await startProcessKvs({ code: "concordia-chat", bus: new EventBus(), env: { ...ON }, connect: chat.connect, installCodexRateCache: chat.install, log: chat.log });
    expect(chatStarted.kvs.enabled).toBe(true);
    expect(chatStarted.relay.mode).toBe("none");
  });

  it("表で KVS を使わないプロセスは、 on が届いても開かない", async () => {
    const h = harness();
    const started = await startProcessKvs({ code: "concordia-control", bus: new EventBus(), env: { ...ON }, connect: h.connect, installCodexRateCache: h.install, log: h.log });
    expect(started.kvs).toBe(NO_KVS);
    expect(h.opened).toEqual([]);
    expect(h.installs).toEqual([]);
    expect(h.log.lines.map((l) => l.message)).toEqual(["kvs not used by process=concordia-control (credential distribution)"]);
  });

  it("開けなければ止めずに KVS 無しで動く。 設定の誤りは止める", async () => {
    const h = harness();
    const started = await startProcessKvs({
      code: "concordia-workflow", bus: new EventBus(), env: { ...ON }, installCodexRateCache: h.install, log: h.log,
      connect: async () => { throw new Error("driver missing"); },
    });
    expect(started.kvs).toBe(NO_KVS);
    expect(h.log.lines).toEqual([{ level: "error", message: "kvs_open_failed process=concordia-workflow reason=Error; running without the KVS" }]);
    await expect(startProcessKvs({ code: "concordia", bus: new EventBus(), env: { CONCORDIA_KVS: "on" }, connect: h.connect, installCodexRateCache: h.install, log: h.log })).rejects.toThrow(/CONCORDIA_KVS_URL/);
    await expect(startProcessKvs({ code: "concordia-nope", bus: new EventBus(), env: {}, log: h.log })).rejects.toThrow(TypeError);
  });

  it("worker の出したイベントが本体の購読側に届く (同じ KVS をはさんで)", async () => {
    const fake = new FakeKvs();
    const connect = async (_target: unknown, options: OpenKvsConnectionsOptions): Promise<KvsConnections> => {
      options.onStatus?.("client", "ready");
      return { client: fake.client(), subscriber: options.subscribe ? fake.subscriber() : null, close: async () => undefined };
    };
    const mainBus = new EventBus();
    const workerBus = new EventBus();
    const seen: string[] = [];
    mainBus.subscribe((event) => { seen.push(event.type); });
    await startProcessKvs({ code: "concordia", bus: mainBus, env: { ...ON }, connect, installCodexRateCache: () => undefined, log: recordingKvsLog() });
    await startProcessKvs({ code: "concordia-workflow", bus: workerBus, env: { ...ON }, connect, installCodexRateCache: () => undefined, log: recordingKvsLog() });
    await new Promise((resolve) => setImmediate(resolve));
    workerBus.emit({ type: "delegation.run_changed", parent_session_id: null, run_id: "run-1", status: "done", ts: 1 });
    await new Promise((resolve) => setImmediate(resolve));
    expect(seen).toEqual(["delegation.run_changed"]);
  });
});
