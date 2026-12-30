import { createServer } from "node:http";
import type { AddressInfo } from "node:net";
import { describe, expect, it, vi } from "vitest";
import { ToolServiceHttp, boundedJson } from "./service-http.js";
import type { ExcubitorClient } from "../excubitor/client.js";
describe("catalog-backed HTTP tools", () => {
  it("uses the declared port and forbids redirects", async () => {
    const catalog = { findService: vi.fn(async () => ({ state: "running", catalog_snapshot: { port: 1234 }, port: 9999 })) };
    const fetchImpl = vi.fn(async () => new Response('{"projects":[]}'));
    await new ToolServiceHttp(catalog as unknown as ExcubitorClient, fetchImpl).request("anatomia", "/api/projects");
    expect(fetchImpl).toHaveBeenCalledWith("http://127.0.0.1:1234/api/projects", expect.objectContaining({ redirect: "error" }));
  });
  it("sends the loopback origin with writes only, over a real request", async () => {
    const seen: Array<[string | undefined, string | undefined, string]> = [];
    const server = createServer((req, res) => {
      let text = "";
      req.on("data", (chunk) => { text += chunk; });
      req.on("end", () => { seen.push([req.method, req.headers.origin, text]); res.end("{}"); });
    });
    await new Promise<void>((done) => server.listen(0, "127.0.0.1", done));
    const { port } = server.address() as AddressInfo;
    const catalog = { findService: vi.fn(async () => ({ state: "running", catalog_snapshot: { port } })) };
    const http = new ToolServiceHttp(catalog as unknown as ExcubitorClient);
    await http.request("praeforma", "/api/projects");
    await http.request("praeforma", "/api/projects/p/spec-fragments", { content: "c" });
    server.closeAllConnections();
    server.close();
    expect(seen).toEqual([["GET", undefined, ""], ["POST", `http://127.0.0.1:${port}`, '{"content":"c"}']]);
  });
  it("reports missing authentication and does not fall back to another endpoint", async () => {
    const catalog = { findService: vi.fn(async () => ({ state: "running", catalog_snapshot: { port: 1234 } })) };
    const fetchImpl = vi.fn(async () => new Response("secret detail", { status: 401 }));
    await expect(new ToolServiceHttp(catalog as unknown as ExcubitorClient, fetchImpl).request("praeforma", "/api/projects"))
      .rejects.toThrow("authentication_required");
    expect(fetchImpl).toHaveBeenCalledTimes(1);
  });
  it("bounds the response body", async () => {
    await expect(boundedJson(new Response('"large"'), 2)).rejects.toThrow("response too large");
  });
});
