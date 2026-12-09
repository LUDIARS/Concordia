import { once } from "node:events";
import { createServer, type Server } from "node:http";
import type { AddressInfo } from "node:net";
import { afterEach, describe, expect, it } from "vitest";
import { WebSocket } from "ws";
import type { SessionsRepo } from "../db/sessions-repo.js";
import { attachWsServer, type WsHandle } from "./ws.js";

/**
 * 接続時のセッション確認と ws_clients の加算は DB の口を通して非同期に行う。 その途中で socket が
 * 切れても、 加算と減算が対になること (ws_clients が残ると sweeper の lost 判定から外れ続ける) を固定する。
 */

const SETUP_TEST_TIMEOUT_MS = 20_000;
const cleanups: Array<() => Promise<void>> = [];

afterEach(async () => {
  for (const cleanup of cleanups.splice(0).reverse()) await cleanup();
});

/** 加算の完了をテストが決める repo。 */
function controlledRepo() {
  let releaseIncrement!: () => void;
  const incrementReleased = new Promise<void>((resolve) => { releaseIncrement = resolve; });
  let incrementStarted!: () => void;
  const incrementCalled = new Promise<void>((resolve) => { incrementStarted = resolve; });
  const counts = { increments: 0, decrements: 0 };
  const repo = {
    findSession: async () => ({ id: "s1", status: "active", metadata: JSON.stringify({ concordia_spawn_id: "spawn-secret" }) }),
    incrementWsClients: async () => {
      incrementStarted();
      await incrementReleased;
      counts.increments += 1;
      return counts.increments - counts.decrements;
    },
    decrementWsClients: async () => {
      counts.decrements += 1;
      return Math.max(0, counts.increments - counts.decrements);
    },
    setStatus: async () => {},
    appendEvent: async () => {},
  } as unknown as SessionsRepo;
  return { repo, counts, releaseIncrement, incrementCalled };
}

async function startWs(repo: SessionsRepo): Promise<string> {
  const httpServer: Server = createServer();
  const listening = once(httpServer, "listening");
  httpServer.listen(0, "127.0.0.1");
  await listening;
  const handle: WsHandle = attachWsServer(httpServer, "/ws", repo);
  cleanups.push(async () => {
    handle.close();
    await new Promise<void>((resolve, reject) => {
      httpServer.close((error) => error ? reject(error) : resolve());
    });
  });
  const { port } = httpServer.address() as AddressInfo;
  return `ws://127.0.0.1:${port}/ws?session=s1&enrollment=spawn-secret`;
}

async function until(check: () => boolean): Promise<void> {
  const deadline = Date.now() + 5_000;
  while (!check()) {
    if (Date.now() > deadline) throw new Error("condition not reached");
    await new Promise((resolve) => setTimeout(resolve, 10));
  }
}

describe("ws connection setup over the async database port", { timeout: SETUP_TEST_TIMEOUT_MS }, () => {
  it("undoes the client count when the socket closed while the count was being added", async () => {
    const { repo, counts, releaseIncrement, incrementCalled } = controlledRepo();
    const ws = new WebSocket(await startWs(repo));
    ws.on("error", () => { /* the client side may see the abort */ });
    await once(ws, "open");
    await incrementCalled;
    const closed = once(ws, "close");
    ws.terminate();
    await closed;
    releaseIncrement();
    await until(() => counts.decrements === 1);
    expect(counts).toEqual({ increments: 1, decrements: 1 });
  });

  it("registers, greets and unregisters exactly once on a normal connection", async () => {
    const { repo, counts, releaseIncrement } = controlledRepo();
    releaseIncrement();
    const ws = new WebSocket(await startWs(repo));
    const [hello] = await once(ws, "message");
    expect(JSON.parse(String(hello))).toMatchObject({ session_id: "s1", registered: true });
    const closed = once(ws, "close");
    ws.close();
    await closed;
    await until(() => counts.decrements === 1);
    expect(counts).toEqual({ increments: 1, decrements: 1 });
  });
});
