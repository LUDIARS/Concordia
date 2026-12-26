import { createServer, type Server } from "node:http";
import type { AddressInfo } from "node:net";
import { afterEach, describe, expect, it } from "vitest";
import { ExcubitorClient } from "./client.js";

const servers: Server[] = [];
afterEach(() => { for (const server of servers.splice(0)) { server.closeAllConnections(); server.close(); } });

/** loopback の偽の Excubitor。 受けた要求を seen に残す。 */
async function excubitor(status: number, body: string | null): Promise<{ client: ExcubitorClient; seen: string[] }> {
  const seen: string[] = [];
  const server = createServer((req, res) => {
    let text = "";
    req.on("data", (chunk) => { text += chunk; });
    req.on("end", () => {
      seen.push(`${req.method} ${req.url} ${req.headers["content-type"]} ${text}`);
      if (body === null) return;   // 答えない
      res.writeHead(status, { "content-type": "application/json" }).end(body);
    });
  });
  servers.push(server);
  await new Promise<void>((done) => server.listen(0, "127.0.0.1", done));
  return { client: new ExcubitorClient({ baseUrl: `http://127.0.0.1:${(server.address() as AddressInfo).port}` }), seen };
}

describe("ExcubitorClient.control", () => {
  it("成功を返す。 送る形は変わらない", async () => {
    const { client, seen } = await excubitor(200, JSON.stringify({ ok: true, exit_code: 0, stderr: "" }));
    expect(await client.control("rv", "start")).toMatchObject({ ok: true, action: "start", exit_code: 0 });
    expect(seen).toEqual(['POST /api/v1/services/rv/control application/json {"action":"start"}']);
  });

  it("502 と 503 に載った結果を、 失敗の結果として読む", async () => {
    const failed = await excubitor(502, JSON.stringify({ ok: false, exit_code: 1, stderr: "port in use" }));
    expect(await failed.client.control("rv", "start")).toMatchObject({ ok: false, stderr: "port in use" });
    const away = await excubitor(503, JSON.stringify({ ok: false, error: "local_control_unavailable", stderr: "" }));
    expect(await away.client.control("rv", "stop")).toMatchObject({ ok: false, exit_code: null, stderr: "local_control_unavailable" });
  });

  it("結果の載っていない失敗・見つからない・時間切れは throw する", async () => {
    await expect((await excubitor(502, "<html>")).client.control("rv", "start")).rejects.toThrow("502");
    await expect((await excubitor(500, JSON.stringify({ ok: false }))).client.control("rv", "start")).rejects.toThrow("500");
    await expect((await excubitor(404, "{}")).client.control("rv", "start")).rejects.toThrow("not found");
    await expect((await excubitor(200, null)).client.control("rv", "start", 50)).rejects.toThrow();
  });
});
