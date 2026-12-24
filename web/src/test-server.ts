/** テスト用の偽の Cc。`"POST /v1/…"` ごとに答えを決め、来た要求を全部覚える。無い口は 404。 */
import { vi } from "vitest";

export interface FakeCall { method: string; url: string; body: unknown; headers: Record<string, string>; signal: AbortSignal | null | undefined }
type Answer = Response | Promise<Response>;
export type Handlers = Record<string, (call: FakeCall) => Answer>;

export function fakeServer(handlers: Handlers) {
  const calls: FakeCall[] = [];
  vi.stubGlobal("fetch", vi.fn(async (url: unknown, init: RequestInit = {}) => {
    const call: FakeCall = {
      method: init.method ?? "GET", url: String(url), headers: (init.headers ?? {}) as Record<string, string>,
      body: typeof init.body === "string" ? JSON.parse(init.body) : undefined, signal: init.signal,
    };
    calls.push(call);
    const path = call.url.split("?")[0];
    const handler = handlers[`${call.method} ${call.url}`] ?? handlers[`${call.method} ${path}`];
    return handler ? handler(call) : json({ error: "not_found" }, 404);
  }));
  const of = (method: string, path: string) => calls.filter((call) => call.method === method && call.url.split("?")[0] === path);
  return { calls, of, handlers };
}

export function json(body: unknown, status = 200): Response {
  return new Response(JSON.stringify(body), { status, headers: { "content-type": "application/json" } });
}
