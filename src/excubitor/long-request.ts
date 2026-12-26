/**
 * 答えが返るまで長くかかる要求 (ビルドを伴うサービスの起動) を送る。
 *
 * 標準の fetch は、 応答の見出しを 300 秒しか待たない (undici の headersTimeout)。 期限は呼び出し側の
 * signal だけで決めたいので、 node:http で送る。 リダイレクトには従わない。
 */

import { request as httpRequest } from "node:http";
import { request as httpsRequest } from "node:https";

export function longRequest(input: Parameters<typeof fetch>[0], init: RequestInit = {}): Promise<Response> {
  const url = new URL(String(input));
  const headers: Record<string, string> = {};
  new Headers(init.headers).forEach((value, name) => { headers[name] = value; });
  const send = url.protocol === "https:" ? httpsRequest : httpRequest;
  return new Promise((resolve, reject) => {
    const req = send(url, {
      method: init.method ?? "GET",
      headers,
      ...(init.signal ? { signal: init.signal } : {}),
    }, (res) => {
      const chunks: Buffer[] = [];
      res.on("data", (chunk: Buffer) => chunks.push(chunk));
      res.on("error", reject);
      res.on("end", () => {
        const status = res.statusCode ?? 502;
        const empty = status === 204 || status === 205 || status === 304;
        resolve(new Response(empty ? null : Buffer.concat(chunks), {
          status,
          headers: { "content-type": res.headers["content-type"] ?? "" },
        }));
      });
    });
    req.on("error", reject);
    req.end(typeof init.body === "string" ? init.body : undefined);
  });
}
