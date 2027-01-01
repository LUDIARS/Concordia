import { once } from "node:events";
import { createServer, type Server } from "node:http";
import { connect, type AddressInfo, type Socket } from "node:net";
import { afterEach, describe, expect, it } from "vitest";
import { WebSocket } from "ws";
import type { SessionsRepo } from "../db/sessions-repo.js";
import { attachWsServer, type WsHandle } from "./ws.js";

/**
 * claim 拒否の観測可能な振る舞いを、 実際の WS サーバごしに固定する。
 *
 * 単体テスト (ws-enrollment.test.ts) は verdict の値までしか見ない。 拒否理由を
 * 分けた目的は 「クライアントが close reason を読んで諦められること」 なので、
 * close code/reason が実際に配線されているかはここで確かめる必要がある。
 */

const CLAIM_TEST_TIMEOUT_MS = 20_000;
const TCP_CONNECT_ATTEMPTS = 3;
const cleanups: Array<() => Promise<void>> = [];

afterEach(async () => {
  for (const cleanup of cleanups.splice(0).reverse()) await cleanup();
});

function repoWith(rows: Record<string, { metadata: string | null }>): SessionsRepo {
  return {
    findSession: (id: string) => rows[id] ?? null,
    incrementWsClients: async () => 1,
    decrementWsClients: async () => 0,
  } as unknown as SessionsRepo;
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
  return `ws://127.0.0.1:${port}/ws`;
}

/**
 * Windows の Node (libuv) は、127.0.0.1 への接続で SYN を送り直さない。 機械が混んでいて
 * 最初の応答が遅れると、サーバが待っていても ETIMEDOUT になる。 claim の中身とは関係が無いので、
 * TCP の接続が時間切れになった時だけつなぎ直す。 ほかの失敗は、そのまま落とす。
 */
async function openSocket(url: string): Promise<Socket> {
  const { hostname, port } = new URL(url);
  for (let attempt = 1; ; attempt += 1) {
    const socket = connect({ host: hostname, port: Number(port) });
    try {
      await once(socket, "connect");
      return socket;
    } catch (error) {
      socket.destroy();
      const timedOut = (error as NodeJS.ErrnoException).code === "ETIMEDOUT";
      if (!timedOut || attempt >= TCP_CONNECT_ATTEMPTS) throw error;
    }
  }
}

async function connectWs(url: string): Promise<WebSocket> {
  const socket = await openSocket(url);
  const ws = new WebSocket(url, { createConnection: () => socket });
  cleanups.push(async () => {
    if (ws.readyState === WebSocket.CLOSED) return;
    // Terminating a connection that is still opening emits an error before close.
    ws.on("error", () => { /* teardown still waits for close */ });
    const closed = new Promise<void>((resolve) => ws.once("close", () => resolve()));
    ws.terminate();
    await closed;
  });
  return ws;
}

/** close の code/reason を待つ。 */
function closeInfo(ws: WebSocket, allowClientAbort = false): Promise<{ code: number; reason: string }> {
  return new Promise((resolve, reject) => {
    if (!allowClientAbort) ws.once("error", reject);
    ws.once("close", (code, reason) => {
      ws.off("error", reject);
      resolve({ code, reason: reason.toString() });
    });
  });
}

function readHello(ws: WebSocket): Promise<string> {
  return new Promise((resolve, reject) => {
    ws.once("message", (data) => resolve(String(data)));
    ws.once("error", reject);
    ws.once("close", (code, reason) => reject(new Error(`closed ${code} ${reason.toString()}`)));
  });
}

// The review runner shares a worker across the HTTP domain. Give the loopback
// handshake and close exchange time to complete when that worker is busy.
describe("ws claim rejection", { timeout: CLAIM_TEST_TIMEOUT_MS }, () => {
  it("存在しない session id は 1008 / unknown session id で閉じる", async () => {
    const url = await startWs(repoWith({}));
    const ws = await connectWs(`${url}?session=not-a-session-id`);

    expect(await closeInfo(ws)).toEqual({ code: 1008, reason: "unknown session id" });
  });

  it("秘密が合わない claim は 1008 / invalid session enrollment で閉じる", async () => {
    const url = await startWs(repoWith({
      s1: { metadata: JSON.stringify({ concordia_spawn_id: "spawn-secret" }) },
    }));
    const ws = await connectWs(`${url}?session=s1&enrollment=wrong-secret`);

    expect(await closeInfo(ws)).toEqual({ code: 1008, reason: "invalid session enrollment" });
  });

  it("2 つの拒否理由は互いに区別できる (同じ文言に潰れていない)", async () => {
    const url = await startWs(repoWith({
      s1: { metadata: JSON.stringify({ concordia_spawn_id: "spawn-secret" }) },
    }));
    const unknown = connectWs(`${url}?session=nope`);
    const mismatch = connectWs(`${url}?session=s1&enrollment=wrong`);

    const [a, b] = await Promise.all([
      unknown.then((ws) => closeInfo(ws)),
      mismatch.then((ws) => closeInfo(ws)),
    ]);
    expect(a.reason).not.toBe(b.reason);
  });

  it("正当な claim は拒否されない", async () => {
    const url = await startWs(repoWith({
      s1: { metadata: JSON.stringify({ concordia_spawn_id: "spawn-secret" }) },
    }));
    const ws = await connectWs(`${url}?session=s1&enrollment=spawn-secret`);

    const hello = await readHello(ws);
    expect(JSON.parse(hello)).toMatchObject({ session_id: "s1" });
  });

  it("拒否された接続が続いてもサーバは生き続ける", async () => {
    // 拒否経路は早期 return するため、 per-socket の 'error' ハンドラを付け忘れると
    // close 直後の ECONNRESET 等で EventEmitter が throw し、 プロセスごと死ぬ
    // (wss の 'error' は server 用で socket を拾わない)。 廃止した agent-client は
    // まさにこの経路を毎秒叩いていたので、 拒否の連打で壊れないことを固定する。
    const url = await startWs(repoWith({
      s1: { metadata: JSON.stringify({ concordia_spawn_id: "spawn-secret" }) },
    }));

    for (let i = 0; i < 5; i += 1) {
      const rejected = await connectWs(`${url}?session=missing-${i}`);
      // 拒否は open を待たずに来ることがある。 どちらの順序でも進めるよう、
      // close を待ちつつ open した場合だけ abort 気味に切って socket error を誘う。
      rejected.on("open", () => { try { rejected.terminate(); } catch { /* ignore */ } });
      rejected.on("error", () => { /* 切断由来の client 側 error は無視 */ });
      await closeInfo(rejected, true);
    }

    // 連打のあとでも正当な claim を受け付けられる = サーバが生きている。
    const ok = await connectWs(`${url}?session=s1&enrollment=spawn-secret`);
    const hello = await readHello(ok);
    expect(JSON.parse(hello)).toMatchObject({ type: "hello", session_id: "s1" });
  });
});
